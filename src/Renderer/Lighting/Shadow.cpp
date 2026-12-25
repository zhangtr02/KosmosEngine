#include "Shadow.h"
#include "Core/JobSystem.h"
#include "Environment.h"
#include "Math/Frustum.h"
#include "Renderer/ShaderTypes.h"

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <utility>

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
                            const SceneRenderSettings& rendering, const RendererSettings& settings)
{
    const auto& bounds = camera.bounds;
    const auto& projection = camera.projection;
    const float nearPlane = camera.nearPlane;
    std::array<std::vector<Plane>, SceneRenderSettings::maxShadowCascades> planes;
    const int count =
        std::clamp(rendering.shadowCascades, 1, SceneRenderSettings::maxShadowCascades);
    scene.renderOptions.z = static_cast<uint32_t>(count);

    // Project the scene box onto the view axis, skipping empty space in front of distant models.
    const float depth = glm::dot(scene.cameraDepth, glm::vec4(bounds.center(), 1.0f));
    const float halfRange = bounds.projectedRadius(glm::vec3(scene.cameraDepth));
    const float sceneFar = std::min(depth + halfRange, camera.farPlane);
    const float limit = rendering.shadowDistance > 0.0f ? rendering.shadowDistance : sceneFar;
    const float shadowFar = std::max(nearPlane + 0.001f, std::min(sceneFar, limit));
    const float shadowNear = std::max(nearPlane, std::min(depth - halfRange, shadowFar - 0.001f));
    if (limit < sceneFar)
        scene.shadowParams.w = shadowFar;

    const glm::vec3 direction(scene.directional.directionType);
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

DepthPass fitLocalShadow(GpuScene& scene, const RenderView& camera, const GpuLight& light,
                         bool isSpot)
{
    const glm::vec3 position(light.positionRange);
    const float range = light.positionRange.w;
    // Unlimited lights still need a finite shadow volume that covers the scene.
    const float shadowRange = range > 0.0f ? range
                                           : glm::distance(position, camera.bounds.center()) +
                                                 std::max(camera.bounds.radius(), 0.001f);
    const float far = std::max(shadowRange, 0.01f);
    const float near = std::min(0.05f, far * 0.01f);
    // Wide spot cones use the cube map to avoid a nearly singular perspective projection.
    const bool useSpotMap = isSpot && light.cone.y >= glm::cos(glm::radians(maxSpotShadowAngle));
    const float angle = useSpotMap ? std::max(glm::acos(light.cone.y), glm::radians(0.1f)) : 0.0f;
    scene.localShadowProjection = {useSpotMap ? 1.0f : 0.0f, glm::tan(angle), far, 0.0f};
    if (useSpotMap)
    {
        auto clip = glm::perspective(2.0f * angle, 1.0f, near, far);
        clip[1][1] *= -1.0f;
        const glm::vec3 direction(light.directionType);
        const glm::vec3 up =
            std::abs(direction.y) > 0.99f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);
        scene.spotViewProjection = clip * glm::lookAt(position, position + direction, up);
    }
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
    }
    return useSpotMap ? DepthPass::Spot : DepthPass::Point;
}

// Bit zero belongs to the camera. All cascades and cube faces fit in one mask.
static_assert(1 + SceneRenderSettings::maxShadowCascades + 6 <= 32);
uint32_t shadowBit(size_t view) { return 2u << view; }
} // namespace

ShadowCache::Caster ShadowCache::casterState(const Renderable& item)
{
    const auto& instance = *item.instance;
    const auto& source = *instance.source;
    const auto& primitive = *item.primitive;
    const auto& material = instance.definitions[primitive.materialIndex];
    const auto& values = instance.materials[primitive.materialIndex];
    const bool masked = material.alphaMode == AlphaMode::Mask;
    // For rigid geometry, the matrix captures motion without invalidating unrelated nodes.
    const bool animated =
        primitive.skin != noSkin || primitive.morphCount || (masked && values.animatedUv);
    return {source.model.id,
            size_t(&primitive - instance.primitives.data()),
            item.transform,
            animated && source.pose ? source.pose->revision : 0,
            masked ? values.baseColorFactor.a : 1.0f,
            masked ? values.alphaCutoff : -1.0f,
            item.doubleSided};
}

ShadowUpdates ShadowCache::update(GpuScene& scene, std::span<Renderable> renderables,
                                  const RenderView& camera, const SceneRenderSettings& rendering,
                                  const RendererSettings& settings, const SceneLights& lights,
                                  JobSystem& jobs)
{
    std::vector<View> views;
    const bool shadows = rendering.shadows && !renderables.empty();
    const bool sun = shadows && lights.directionalShadow;
    const int local = shadows ? lights.localShadow : -1;
    scene.shadowParams = {float(sun), settings.shadowNormalBias,
                          settings.shadowPcf ? settings.shadowFilterRadius : 0.0f, 0.0f};
    if (sun)
    {
        auto planes = fitDirectionalCascades(scene, camera, rendering, settings);
        for (uint32_t i = 0; i < scene.renderOptions.z; ++i)
            views.push_back({DepthPass::Directional, i, scene.directionalViewProjections[i],
                             std::move(planes[i])});
    }
    ShadowUpdates updates;
    scene.localShadowParams = {float(local), settings.shadowBias, 0.0f, 0.0f};
    if (local >= 0)
    {
        const auto& light = lights.local[local];
        updates.localIsSpot = light.directionType.w == static_cast<float>(PunctualLightType::Spot);
        const auto type = fitLocalShadow(scene, camera, light, updates.localIsSpot);
        const glm::vec4 positionFar(glm::vec3(light.positionRange), scene.localShadowProjection.z);
        if (type == DepthPass::Spot)
            views.push_back({type, 0, scene.spotViewProjection, {}, positionFar});
        else
            for (uint32_t i = 0; i < scene.pointViewProjections.size(); ++i)
                views.push_back({type, i, scene.pointViewProjections[i], {}, positionFar});
    }

    uint32_t changedViews = 0;
    // A snapped projection can stay fixed while its caster silhouette changes.
    for (size_t i = 0; i < views.size(); ++i)
        if (i >= views_.size() || views[i] != views_[i])
            changedViews |= shadowBit(i);
    views_ = std::move(views);
    if (views_.empty())
    {
        casters_.clear();
        return {};
    }

    const auto dirty = updateVisibility(renderables, changedViews, jobs);
    for (size_t i = 0; i < views_.size(); ++i)
    {
        if (!(dirty & shadowBit(i)))
            continue;
        const auto& view = views_[i];
        auto& passes = view.type == DepthPass::Directional ? updates.sun : updates.local;
        // Even an empty dirty layer needs a depth clear.
        auto& pass = passes.emplace_back(ShadowPass{view.type, view.layer, {}});
        for (const auto& item : renderables)
            if (item.visibility & shadowBit(i))
                pass.draws.push_back({&item});
    }
    return updates;
}

uint32_t ShadowCache::updateVisibility(std::span<Renderable> renderables, uint32_t changedViews,
                                       JobSystem& jobs)
{
    // Each caster has one stable slot. Only values survive the frame, never pointers.
    std::vector<Renderable*> items;
    items.reserve(renderables.size());
    for (auto& item : renderables)
        if (item.castsShadow())
            items.push_back(&item);

    uint32_t dirty = changedViews;
    const size_t previousCount = casters_.size();
    for (size_t i = items.size(); i < previousCount; ++i)
        dirty |= casters_[i].visibility;
    casters_.resize(items.size());

    const auto updateRange = [&](size_t begin, size_t end)
    {
        uint32_t changedLayers = 0;
        const Renderable* lastCaster = nullptr;
        for (size_t i = begin; i < end; ++i)
        {
            auto& item = *items[i];
            auto& cached = casters_[i];
            const auto state = casterState(item);
            const bool changed = i >= previousCount || state != cached.state;
            if (changed || changedViews)
            {
                uint32_t visible = 0;
                if (lastCaster && item.sharesBounds(*lastCaster))
                    visible = lastCaster->visibility & ~Renderable::cameraBit;
                else
                {
                    for (size_t viewIndex = 0; viewIndex < views_.size(); ++viewIndex)
                    {
                        const auto bit = shadowBit(viewIndex);
                        const auto& view = views_[viewIndex];
                        if (!changed && !(changedViews & bit))
                            visible |= cached.visibility & bit;
                        else if (item.intersects(view.clip, view.planes))
                            visible |= bit;
                    }
                }
                // Clear old shadows too when a caster leaves a layer.
                if (changed)
                    changedLayers |= cached.visibility | visible;
                cached = {state, visible};
            }
            item.visibility |= cached.visibility;
            lastCaster = &item;
        }
        return changedLayers;
    };

    // Stationary views usually need only a state comparison. Avoid waking workers too early.
    const size_t threshold = changedViews ? 512 : 4096;
    if (items.size() < threshold)
        return dirty | updateRange(0, items.size());

    constexpr size_t grain = 128;
    std::vector<uint32_t> masks((items.size() + grain - 1) / grain);
    jobs.parallelFor(items.size(), grain,
                     [&](size_t begin, size_t end)
                     {
                         masks[begin / grain] = updateRange(begin, end);
                     });
    for (auto mask : masks)
        dirty |= mask;
    return dirty;
}
