#pragma once

#include "Math/Plane.h"
#include "RenderSettings.h"
#include "RenderTypes.h"
#include <array>
#include <optional>
#include <vector>

struct GpuScene;

inline constexpr uint32_t shadowMapSize = 2048;

enum class DepthPass
{
    Camera,
    Directional,
    Point,
    Spot
};

struct ShadowLights
{
    int directional;
    int local;
};

struct ShadowUpdates
{
    std::span<const glm::mat4> sun;
    DepthPass localType{};
    std::span<const glm::mat4> local;
};

class ShadowCache
{
  public:
    // Returned projections borrow scene and contain only maps that need redrawing.
    ShadowUpdates update(GpuScene& scene, std::span<const ModelInstance> instances,
                         const RenderView& camera, const RenderSettings& settings,
                         ShadowLights lights);
    std::span<const Plane> casterPlanes(size_t layer) const { return sunCasterPlanes_[layer]; }

  private:
    struct ShadowCaster
    {
        size_t model;
        glm::mat4 transform;
        uint32_t variant;
        uint64_t poseRevision;
        bool operator==(const ShadowCaster&) const = default;
    };
    struct LocalShadowKey
    {
        DepthPass type;
        glm::vec4 positionFar;
        glm::mat4 spotProjection;
        bool operator==(const LocalShadowKey&) const = default;
    };
    void updateShadowCasters(std::span<const ModelInstance> scene);
    std::vector<ShadowCaster> shadowCasters_;
    std::vector<glm::mat4> cachedSunShadows_;
    std::array<std::vector<Plane>, RenderSettings::maxShadowCascades> sunCasterPlanes_;
    std::optional<LocalShadowKey> cachedLocalShadow_;
};
