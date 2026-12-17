#include "Shadow.h"
#include "Math/Frustum.h"
#include "ShaderTypes.h"

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <iterator>
#include <limits>

namespace
{
constexpr float maxSpotShadowAngle = 80.0f;

// A caster can reach the slice if a ray from it along the light direction enters the frustum.
// Use inward-facing planes, so a point is inside when every plane distance is non-negative.
std::vector<Plane> casterPlanes(const Frustum& slice, glm::vec3 direction, float padding)
{
    std::vector<Plane> result;
    result.reserve(12);
    const auto add = [&](const Plane& plane)
    {
        // Skip degenerate edges parallel to the light before adding world-space padding.
        if (auto unit = plane.normalized(1e-5f))
        {
            unit->offset += padding;
            result.push_back(*unit);
        }
    };
    for (const auto& exit : slice.planes)
    {
        const float a = glm::dot(exit.normal, direction);
        if (a > 0.0f)
            continue;
        // A ray already outside an exit plane cannot get back inside.
        add(exit);
        for (const auto& entry : slice.planes)
        {
            const float b = glm::dot(entry.normal, direction);
            // Entry must precede exit. Combining the two planes cancels the ray distance
            // and gives a silhouette plane parallel to the light.
            if (b > 0.0f)
                add(Plane(b * exit.coefficients() - a * entry.coefficients()));
        }
    }
    return result;
}

auto fitDirectionalCascades(GpuScene& scene, const RenderView& camera,
                            const RenderSettings& settings, int lightIndex)
{
    const auto& bounds = camera.bounds;
    const auto& projection = camera.projection;
    const float nearPlane = camera.nearPlane;
    std::array<std::vector<Plane>, RenderSettings::maxShadowCascades> planes;
    const int count = std::clamp(settings.shadowCascades, 1, RenderSettings::maxShadowCascades);
    scene.renderOptions.z = static_cast<uint32_t>(count);
    scene.cameraDepth = -glm::transpose(camera.view)[2];

    // Project the scene box onto the view axis, skipping empty space in front of distant models.
    const float depth = glm::dot(scene.cameraDepth, glm::vec4(bounds.center(), 1.0f));
    const float halfRange = bounds.projectedRadius(glm::vec3(scene.cameraDepth));
    const float sceneFar = depth + halfRange;
    const float limit = settings.shadowDistance > 0.0f ? settings.shadowDistance : sceneFar;
    const float shadowFar = std::max(nearPlane + 0.001f, std::min(sceneFar, limit));
    const float shadowNear = std::max(nearPlane, std::min(depth - halfRange, shadowFar - 0.001f));
    if (limit < sceneFar)
        scene.shadowParams.w = shadowFar;

    const glm::vec3 direction(scene.lights[lightIndex].directionType);
    const glm::vec3 up = std::abs(direction.y) > 0.99f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);
    const glm::mat4 lightView = glm::lookAt(glm::vec3(0.0f), direction, up);
    const glm::mat4 lightFromCamera = lightView * glm::inverse(camera.view);
    const float casterNearZ =
        -glm::dot(direction, bounds.center()) + bounds.projectedRadius(direction);
    const glm::vec2 frustumSlope = 1.0f / glm::vec2(projection[0][0], projection[1][1]);
    // Allow for receiver normal bias, diagonal PCF taps and the texel footprint.
    const float margin =
        std::sqrt(2.0f) * (std::abs(scene.shadowParams.y) + std::abs(scene.shadowParams.z) + 1.0f);

    float sliceNear = shadowNear;
    for (int i = 0; i < count; ++i)
    {
        const float fraction = float(i + 1) / float(count);
        const float logarithmic = shadowNear * std::pow(shadowFar / shadowNear, fraction);
        const float linear = std::lerp(shadowNear, shadowFar, fraction);
        const float sliceFar =
            i + 1 == count ? shadowFar : std::lerp(linear, logarithmic, settings.shadowSplitLambda);
        const float halfDepth = (sliceFar - sliceNear) * 0.5f;
        const glm::vec3 center(lightFromCamera * glm::vec4(0, 0, -(sliceNear + halfDepth), 1));
        // Enclose the slice in a sphere so turning the camera doesn't change the XY scale.
        const glm::vec2 farCorner = frustumSlope * sliceFar;
        const float radius = std::sqrt(glm::dot(farCorner, farCorner) + halfDepth * halfDepth);
        // Leave a margin for snapping the center and sampling around the receiver.
        const float mapRadius = radius * float(shadowMapSize) / float(shadowMapSize - 16);
        const float texelSize = 2.0f * mapRadius / float(shadowMapSize);
        const glm::vec2 snapped = glm::round(glm::vec2(center) / texelSize) * texelSize;

        // Keep casters toward the light even if they're outside this camera slice.
        const float nearZ = std::max(casterNearZ, center.z + radius);
        const float farZ = center.z - radius;
        auto lightProjection =
            glm::ortho(snapped.x - mapRadius, snapped.x + mapRadius, snapped.y - mapRadius,
                       snapped.y + mapRadius, -nearZ, -farZ);
        lightProjection[1][1] *= -1.0f;
        lightProjection[3][1] *= -1.0f;
        scene.directionalViewProjections[i] = lightProjection * lightView;
        scene.cascadeEnds[i] = sliceFar;
        scene.cascadeBias[i] = settings.shadowBias * std::abs(lightProjection[2][2]);
        scene.cascadeTexelSize[i] = texelSize;
        const auto slice = Frustum::fromSlice(scene.viewProjection, sliceNear, sliceFar);
        planes[i] =
            casterPlanes(slice, direction, margin * texelSize + std::abs(settings.shadowBias));
        sliceNear = sliceFar;
    }
    return planes;
}
} // namespace

void ShadowCache::updateShadowCasters(std::span<const ModelInstance> scene)
{
    const auto caster = [](const ModelInstance& instance)
    {
        return ShadowCaster{instance.model.index, instance.transform, instance.materialVariant,
                            instance.pose ? instance.pose->revision : 0};
    };
    if (std::ranges::equal(scene, shadowCasters_, {}, caster))
        return;
    cachedSunShadows_.clear();
    cachedLocalShadow_.reset();
    shadowCasters_.clear();
    std::ranges::transform(scene, std::back_inserter(shadowCasters_), caster);
}

ShadowUpdates ShadowCache::update(GpuScene& scene, std::span<const ModelInstance> instances,
                                  const RenderView& camera, const RenderSettings& settings,
                                  ShadowLights lights)
{
    const int directionalIndex = lights.directional;
    const int localIndex = lights.local;
    ShadowUpdates shadowUpdates;
    const bool directionalShadow = settings.shadows && directionalIndex >= 0 && !instances.empty();
    const int shadowIndex = settings.shadows ? localIndex : -1;
    scene.shadowParams = {directionalShadow ? float(directionalIndex) : -1.0f,
                          settings.shadowNormalBias,
                          settings.shadowPcf ? settings.shadowFilterRadius : 0.0f, 0.0f};
    if (directionalShadow || shadowIndex >= 0)
        updateShadowCasters(instances);
    if (directionalShadow)
    {
        auto planes = fitDirectionalCascades(scene, camera, settings, directionalIndex);
        const auto cascades = std::span<const glm::mat4>(scene.directionalViewProjections)
                                  .first(scene.renderOptions.z);
        // The camera silhouette can move even when the snapped projection stays unchanged.
        if (!std::ranges::equal(cachedSunShadows_, cascades) || sunCasterPlanes_ != planes)
        {
            cachedSunShadows_.assign(cascades.begin(), cascades.end());
            sunCasterPlanes_ = std::move(planes);
            shadowUpdates.sun = cascades;
        }
    }
    scene.localShadowParams = {float(shadowIndex), settings.shadowBias, 0.0f, 0.0f};
    if (shadowIndex >= 0)
    {
        const auto& light = scene.lights[shadowIndex];
        const glm::vec3 position(light.positionRange);
        const float range = light.positionRange.w;
        // Unlimited lights still need a finite shadow volume that covers the scene.
        const float shadowRange = range > 0.0f ? range
                                               : glm::distance(position, camera.bounds.center()) +
                                                     std::max(camera.bounds.radius(), 0.001f);
        const float far = std::max(shadowRange, 0.01f);
        const float near = std::min(0.05f, far * 0.01f);
        // Wide spot cones use the cube map to avoid a nearly singular perspective projection.
        const bool spot = light.directionType.w == static_cast<float>(PunctualLightType::Spot) &&
                          light.cone.y >= glm::cos(glm::radians(maxSpotShadowAngle));
        const float angle = spot ? std::max(glm::acos(light.cone.y), glm::radians(0.1f)) : 0.0f;
        scene.localShadowProjection = {spot ? 1.0f : 0.0f, glm::tan(angle), far, 0.0f};
        if (spot)
        {
            auto clip = glm::perspective(2.0f * angle, 1.0f, near, far);
            clip[1][1] *= -1.0f;
            const glm::vec3 direction(light.directionType);
            const glm::vec3 up =
                std::abs(direction.y) > 0.99f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);
            scene.spotViewProjection = clip * glm::lookAt(position, position + direction, up);
        }
        const auto type = spot ? DepthPass::Spot : DepthPass::Point;
        const LocalShadowKey key{type, glm::vec4(position, far),
                                 spot ? scene.spotViewProjection : glm::mat4(1.0f)};
        if (cachedLocalShadow_ != key)
        {
            cachedLocalShadow_ = key;
            shadowUpdates.localType = type;
            if (spot)
                shadowUpdates.local = {&scene.spotViewProjection, 1};
            else
            {
                // Vulkan cube face order: +X, -X, +Y, -Y, +Z, -Z. Keep projection Y as-is.
                const auto clip = glm::perspective(glm::radians(90.0f), 1.0f, near, far);
                const std::array<glm::vec3, 6> directions{
                    {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}};
                const std::array<glm::vec3, 6> up{
                    {{0, -1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}, {0, -1, 0}, {0, -1, 0}}};
                for (size_t face = 0; face < directions.size(); ++face)
                    scene.pointViewProjections[face] =
                        clip * glm::lookAt(position, position + directions[face], up[face]);
                shadowUpdates.local = scene.pointViewProjections;
            }
        }
    }
    return shadowUpdates;
}
