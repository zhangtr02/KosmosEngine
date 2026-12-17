#include "RenderQueue.h"
#include "Math/Frustum.h"

#include <algorithm>
#include <bit>
#include <cmath>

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
                                           const glm::mat4& clip)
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
            // Offscreen geometry is still eligible to cast shadows.
            if (!result.empty() && item.sharesBounds(result.back()))
                item.visibility = result.back().visibility;
            else if (item.intersects(clip))
                item.visibility = Renderable::cameraBit;
            result.push_back(item);
        }
    }
    return result;
}

RenderQueue buildRenderQueue(std::span<const Renderable> renderables, const glm::mat4& view)
{
    RenderQueue lists;
    for (const auto& item : renderables)
    {
        if (!(item.visibility & Renderable::cameraBit))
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
