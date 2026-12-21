#include "RenderQueue.h"
#include "Math/Frustum.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace
{
bool compatible(const Renderable& a, const Renderable& b, bool plainDepth)
{
    if (a.instance->source->model.index != b.instance->source->model.index ||
        a.mirrored != b.mirrored || a.doubleSided != b.doubleSided)
        return false;

    const auto& left = *a.part;
    const auto& right = *b.part;
    // Depth can ignore material bindings only if neither draw tests alpha.
    const auto materials = a.instance->definitions;
    if (plainDepth && materials[left.materialIndex].alphaMode == AlphaMode::Opaque)
        return materials[right.materialIndex].alphaMode == AlphaMode::Opaque;

    // Instances may share rest materials, but animated material values can differ.
    return left.materialIndex == right.materialIndex &&
           a.instance->materials.data() == b.instance->materials.data() &&
           left.hasNormals == right.hasNormals && left.deriveTangent == right.deriveTangent &&
           left.flatMorphNormals == right.flatMorphNormals;
}

// Merge consecutive draws only. Reordering inside a Z bucket can change coplanar pixels.
uint32_t batchSize(std::span<const DrawItem> draws, bool plainDepth)
{
    const auto eligible = [plainDepth](const Renderable& item)
    {
        return plainDepth ? item.batchable : item.deferCull;
    };
    const auto& first = *draws.front().renderable;
    if (!eligible(first))
        return 1;
    uint32_t count = 1;
    while (count < draws.size())
    {
        const auto& next = *draws[count].renderable;
        if (!eligible(next) || !compatible(first, next, plainDepth))
            break;
        ++count;
    }
    return count;
}
} // namespace

bool Renderable::intersects(const glm::mat4& clip, std::span<const Plane> planes) const
{
    if (!bounds)
        return true;
    if (!Frustum::fromMatrix(clip * transform).intersects(*bounds))
        return false;
    // Test the caster silhouette in the same local space as the mesh bounds.
    for (const auto& plane : planes)
        if (plane.toLocal(transform).outside(*bounds))
            return false;
    return true;
}

std::vector<Renderable> prepareRenderables(std::span<const RenderInstance> instances,
                                           const glm::mat4& clip, uint32_t gpuLimit)
{
    size_t count = 0;
    for (const auto& instance : instances)
        count += instance.parts.size();
    std::vector<Renderable> result;
    result.reserve(count);
    for (const auto& instance : instances)
    {
        const auto& source = *instance.source;
        for (const auto& part : instance.parts)
        {
            if (!source.nodeVisible(part.node) || !part.usesVariant(source.materialVariant))
                continue;
            const bool skinned = part.skin != noSkin;
            const auto transform = skinned ? source.transform : source.nodeTransform(part.node);
            const float determinant = glm::determinant(glm::mat3(transform));
            if (!std::isfinite(determinant))
                continue;
            // Rigid bounds do not cover skinning or morph animation.
            const auto& bounds = source.model.scene->nodes[part.node].meshBounds;
            const auto& material = instance.definitions[part.materialIndex];
            const auto& values = instance.materials[part.materialIndex];
            Renderable item{&instance,
                            &part,
                            bounds && !skinned && !part.morphCount ? &*bounds : nullptr,
                            transform,
                            determinant < 0.0f,
                            material.doubleSided && values.advanced.transmission.y == 0.0f,
                            material.alphaMode == AlphaMode::Blend,
                            values.advanced.transmission.x > 0.0f};
            // Defer only rigid camera draws. Shadow views still test every caster independently.
            item.batchable = gpuLimit && item.bounds && !item.blend && !item.transmission &&
                             part.topology == PrimitiveTopology::Triangles && !part.firstInstance &&
                             part.instanceCount == 1;
            if (item.batchable)
            {
                --gpuLimit;
                // Only defer likely Forward batches. Isolated materials can be rejected
                // before sorting, but still participate in cross-material depth batches.
                if (!result.empty() && result.back().batchable &&
                    compatible(result.back(), item, false))
                    result.back().deferCull = item.deferCull = true;
            }
            result.push_back(item);
        }
    }
    const Renderable* previous = nullptr;
    for (auto& item : result)
    {
        if (item.deferCull)
            continue;
        if (previous && item.sharesBounds(*previous))
            item.visibility = previous->visibility;
        else if (item.intersects(clip))
            item.visibility = Renderable::cameraBit;
        previous = &item;
    }
    return result;
}

RenderQueue buildRenderQueue(std::span<const Renderable> renderables, const glm::mat4& view)
{
    RenderQueue lists;
    for (const auto& item : renderables)
    {
        if (item.deferCull)
            lists.hasDeferredCulling = true;
        else if (!(item.visibility & Renderable::cameraBit))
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
        const auto& part = *item.part;
        const auto model =
            part.skin == noSkin ? item.transform : item.instance->source->nodeTransform(part.node);
        const auto center = model * glm::vec4(part.center, 1);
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

void RenderQueue::batchOpaque(const glm::mat4& clip, bool plainDepth)
{
    // Sorting can split a run. Resolve any newly isolated candidate on the CPU.
    if (hasDeferredCulling)
    {
        auto remaining = std::span(opaque);
        size_t kept = 0;
        while (!remaining.empty())
        {
            const auto count = batchSize(remaining, false);
            for (auto item : remaining.first(count))
            {
                if (count > 1)
                    item.forwardCount = count;
                else if (item.renderable->deferCull && !item.renderable->intersects(clip))
                {
                    ++culled;
                    continue;
                }
                opaque[kept++] = item;
            }
            remaining = remaining.subspan(count);
        }
        opaque.resize(kept);
    }
    else if (!plainDepth)
        return;

    // Depth batches are supersets of Forward batches. Assign one slot per draw
    // in the shared command buffer and skip direct-only draws.
    auto remaining = std::span(opaque);
    while (!remaining.empty())
    {
        const auto count =
            plainDepth ? batchSize(remaining, true) : std::max(1u, remaining.front().forwardCount);
        if (count > 1)
        {
            for (auto& item : remaining.first(count))
            {
                item.depthCount = count;
                item.firstCommand = commandCount++;
            }
        }
        remaining = remaining.subspan(count);
    }
}
