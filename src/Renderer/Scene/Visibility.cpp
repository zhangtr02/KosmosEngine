#include "Visibility.h"
#include "Core/JobSystem.h"
#include "Math/Frustum.h"

#include <algorithm>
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
