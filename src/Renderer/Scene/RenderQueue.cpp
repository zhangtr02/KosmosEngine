#include "RenderQueue.h"
#include <algorithm>
#include <bit>
#include <cmath>

namespace
{
enum class Batch
{
    Material,
    Depth,
    Bindless
};

bool compatible(const Renderable& a, const Renderable& b, Batch batch)
{
    if (a.instance->source->model.id != b.instance->source->model.id || a.mirrored != b.mirrored ||
        a.doubleSided != b.doubleSided)
        return false;

    const auto& left = *a.primitive;
    const auto& right = *b.primitive;
    // Depth can ignore material bindings only if neither draw tests alpha.
    const auto materials = a.instance->definitions;
    if (batch == Batch::Depth && materials[left.materialIndex].alphaMode == AlphaMode::Opaque)
        return materials[right.materialIndex].alphaMode == AlphaMode::Opaque;

    // Instances may share rest materials, but animated material values can differ.
    if (batch != Batch::Bindless && (left.materialIndex != right.materialIndex ||
                                     a.instance->materials.data() != b.instance->materials.data()))
        return false;
    return left.hasNormals == right.hasNormals && left.deriveTangent == right.deriveTangent &&
           left.flatMorphNormals == right.flatMorphNormals;
}

// Merge consecutive draws only. Reordering inside a Z bucket can change coplanar pixels.
uint32_t batchSize(std::span<const DrawItem> draws, Batch batch)
{
    const auto& first = *draws.front().renderable;
    uint32_t count = 1;
    while (count < draws.size())
    {
        const auto& next = *draws[count].renderable;
        if (next.path == DrawPath::Direct ||
            (batch == Batch::Bindless && !next.supportsBindless()) ||
            !compatible(first, next, batch))
            break;
        ++count;
    }
    return count;
}
} // namespace

RenderQueue buildRenderQueue(std::span<const Renderable> renderables, const glm::mat4& view)
{
    RenderQueue lists;
    for (const auto& item : renderables)
    {
        if (item.path == DrawPath::Direct && !(item.visibility & Renderable::cameraBit))
        {
            ++lists.culled;
            continue;
        }
        lists.needsTransmissionBackground |= item.transmission;
        if (!item.blend && item.transmission)
        {
            lists.transmissive.push_back({&item});
            continue;
        }
        // Skinned vertices use the instance matrix, but sorting uses the node's center.
        const auto& primitive = *item.primitive;
        const auto model = primitive.skin == noSkin
                               ? item.transform
                               : item.instance->source->nodeTransform(primitive.node);
        const auto center = model * glm::vec4(primitive.center, 1);
        const float depth = (view * center).z;
        auto& list = item.blend ? lists.blended : lists.opaque;
        list.push_back({&item, std::isfinite(depth) ? depth : 0.0f});
    }
    // Front to back, preserving submission order within each bucket. The top 10 float bits
    // retain the exponent and one mantissa bit, giving two buckets per doubling of distance.
    const auto zBucket = [](const DrawItem& item)
    {
        const float distance = std::max(0.0f, -item.viewDepth);
        return std::bit_cast<uint32_t>(distance) >> 22;
    };
    std::ranges::stable_sort(lists.opaque, {}, zBucket);
    // Blending still needs the full view-space Z, farthest (most negative) first.
    std::ranges::stable_sort(lists.blended, {}, &DrawItem::viewDepth);
    return lists;
}

void RenderQueue::batchOpaque(bool surface)
{
    // Every GPU candidate owns a command, even when no neighbour can join its batch.
    // Both passes read these commands in the same stable Z order.
    uint32_t forwardLeft = 0, depthLeft = 0;
    auto remaining = std::span(opaque);
    while (!remaining.empty())
    {
        auto& item = remaining.front();
        if (item.renderable->path == DrawPath::Indirect)
        {
            item.firstCommand = commandCount++;
            if (!forwardLeft)
            {
                const bool bindless = item.renderable->supportsBindless();
                hasBindless |= bindless;
                forwardLeft = batchSize(remaining, bindless ? Batch::Bindless : Batch::Material);
                item.forwardCount = forwardLeft;
            }
            // Surface uses the same materials and compacted commands as Forward.
            // Pure depth can merge more draws across opaque materials.
            if (!depthLeft)
            {
                depthLeft = surface ? item.forwardCount : batchSize(remaining, Batch::Depth);
                item.depthCount = depthLeft;
            }
            --forwardLeft;
            --depthLeft;
        }
        remaining = remaining.subspan(1);
    }
}
