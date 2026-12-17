#include "RenderQueue.h"
#include "Math/Frustum.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace
{
bool outsideFrustum(const Aabb& bounds, const glm::mat4& worldFromLocal,
                    const glm::mat4& clipFromWorld, std::span<const Plane> casterPlanes)
{
    if (!Frustum::fromMatrix(clipFromWorld * worldFromLocal).intersects(bounds))
        return true;
    // Transform the extra world-space planes into the same local space as the mesh bounds.
    for (const auto& plane : casterPlanes)
        if (plane.toLocal(worldFromLocal).outside(bounds))
            return true;
    return false;
}
} // namespace

bool DrawCuller::visible(const ModelInstance& instance, const Draw& part)
{
    // Rigid bounds do not cover skinning or morph animation.
    if (part.skin != noSkin || part.morphCount)
        return true;
    if (&instance != testedInstance || part.node != testedNode)
    {
        testedInstance = &instance;
        testedNode = part.node;
        const auto& bounds = instance.model.scene->nodes[part.node].meshBounds;
        nodeOutside = bounds && outsideFrustum(*bounds, instance.nodeTransform(part.node), clip,
                                               casterPlanes);
    }
    return !nodeOutside;
}

RenderQueue buildRenderQueue(std::span<const RenderInstance> instances, const glm::mat4& view,
                             const glm::mat4& clip, bool collectShadowCasters)
{
    RenderQueue lists;
    DrawCuller cameraCull{clip};
    for (auto instance = instances.begin(); instance != instances.end(); ++instance)
    {
        const auto& source = *instance->source;
        if (source.selected)
            lists.selectedId = instance->objectId;
        for (const auto& part : instance->parts)
        {
            if (!source.nodeVisible(part.node) || !part.usesVariant(source.materialVariant))
                continue;
            const auto& material = instance->definitions[part.materialIndex];
            const bool blend = material.alphaMode == AlphaMode::Blend;
            const bool transmission =
                instance->materials[part.materialIndex].advanced.transmission.x > 0.0f;
            DrawItem item{&*instance, &part};
            // A caster outside the camera can still shadow something inside it.
            if (collectShadowCasters && !blend && !transmission)
                lists.shadowCasters.push_back(item);
            if (!cameraCull.visible(source, part))
            {
                ++lists.culled;
                continue;
            }
            lists.needsTransmissionBackground |= transmission;
            if (!blend && transmission)
            {
                lists.transmissive.push_back(item);
                continue;
            }
            const auto center = source.nodeTransform(part.node) * glm::vec4(part.center, 1);
            const float depth = (view * center).z;
            item.viewDepth = std::isfinite(depth) ? depth : 0.0f;
            (blend ? lists.blended : lists.opaque).push_back(item);
        }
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
