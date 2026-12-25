#include "RenderQueue.h"
#include "Core/JobSystem.h"
#include "Math/Frustum.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace
{
Renderable preparePrimitive(const PreparedInstance& instance, const MeshPrimitive& primitive,
                            const glm::mat4& clip, uint32_t& remaining, const Renderable* last)
{
    const auto& source = *instance.source;
    if (!source.nodeVisible(primitive.node) || !primitive.usesVariant(source.materialVariant))
        return {};
    const bool skinned = primitive.skin != noSkin;
    const auto transform = skinned ? source.transform : source.nodeTransform(primitive.node);
    const float determinant = glm::determinant(glm::mat3(transform));
    if (!std::isfinite(determinant))
        return {};
    // Rigid bounds do not cover skinning or morph animation.
    const auto& bounds = source.model.scene->nodes[primitive.node].meshBounds;
    const auto& material = instance.definitions[primitive.materialIndex];
    const auto& values = instance.materials[primitive.materialIndex];
    Renderable item{&instance,
                    &primitive,
                    bounds && !skinned && !primitive.morphCount ? &*bounds : nullptr,
                    transform,
                    determinant < 0.0f,
                    material.doubleSided && values.advanced.transmission.y == 0.0f,
                    material.alphaMode == AlphaMode::Blend,
                    values.advanced.transmission.x > 0.0f};
    // Only rigid, single-instance triangles can use firstInstance as a draw index.
    if (remaining && item.bounds && !item.blend && !item.transmission &&
        primitive.topology == PrimitiveTopology::Triangles && !primitive.firstInstance &&
        primitive.instanceCount == 1)
    {
        --remaining;
        item.path = DrawPath::Indirect;
    }
    else if (last && last->path == DrawPath::Direct && item.sharesBounds(*last))
        item.visibility = last->visibility;
    else if (item.intersects(clip))
        item.visibility = Renderable::cameraBit;
    return item;
}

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

std::vector<Renderable> prepareRenderables(std::span<const PreparedInstance> instances,
                                           const glm::mat4& clip, uint32_t gpuLimit,
                                           JobSystem& jobs)
{
    // One model can contain thousands of primitives. Split the flattened sequence,
    // looking up the first instance just once per block.
    std::vector<size_t> ends;
    ends.reserve(instances.size());
    size_t count = 0;
    for (const auto& instance : instances)
    {
        count += instance.primitives.size();
        ends.push_back(count);
    }
    if (!count)
        return {};

    // Only the overflow case needs a shared, ordered indirect draw budget.
    const bool parallel = count >= 1024 && (!gpuLimit || count <= gpuLimit);
    const size_t grain = parallel ? 128 : count;
    std::vector<Renderable> result(count);
    jobs.parallelFor(count, grain,
                     [&](size_t begin, size_t end)
                     {
                         auto remaining = gpuLimit;
                         const Renderable* last = nullptr;
                         size_t index =
                             std::upper_bound(ends.begin(), ends.end(), begin) - ends.begin();
                         while (begin < end)
                         {
                             const auto& instance = instances[index];
                             const size_t base = ends[index] - instance.primitives.size();
                             const size_t stop = std::min(end, ends[index]);
                             for (; begin < stop; ++begin)
                             {
                                 const auto& primitive = instance.primitives[begin - base];
                                 auto& item = result[begin];
                                 item =
                                     preparePrimitive(instance, primitive, clip, remaining, last);
                                 if (item.instance)
                                     last = &item;
                             }
                             ++index;
                         }
                     });
    // Filtered slots are empty. Preserve source order for depth ties and batching.
    std::erase_if(result,
                  [](const Renderable& item)
                  {
                      return !item.instance;
                  });
    return result;
}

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
