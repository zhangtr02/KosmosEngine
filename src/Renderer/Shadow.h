#pragma once

#include "RenderQueue.h"
#include "RenderSettings.h"
#include "Scene/SceneRenderSettings.h"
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

struct SceneLights;

struct ShadowPass
{
    DepthPass type;
    uint32_t layer;
    std::vector<DrawItem> draws;
};

struct ShadowUpdates
{
    std::vector<ShadowPass> sun;
    std::vector<ShadowPass> local;
    bool localIsSpot = false; // Wide spot lights share the point shadow projection.
    bool empty() const { return sun.empty() && local.empty(); }
};

class ShadowCache
{
  public:
    ShadowUpdates update(GpuScene& scene, std::span<Renderable> renderables,
                         const RenderView& camera, const SceneRenderSettings& rendering,
                         const RenderSettings& settings, const SceneLights& lights);

  private:
    struct View
    {
        DepthPass type;
        uint32_t layer;
        glm::mat4 clip;
        std::vector<Plane> planes;
        glm::vec4 positionFar{}; // Local lights write normalized radial distance.
        bool operator==(const View&) const = default;
    };
    struct Caster
    {
        ModelId model;
        size_t part;
        glm::mat4 transform;
        uint64_t poseRevision;
        float alpha;
        float cutoff;
        bool doubleSided;
        bool operator==(const Caster&) const = default;
    };
    struct CachedCaster
    {
        Caster state;
        uint32_t visibility{};
    };
    static Caster casterState(const Renderable& item);
    uint32_t updateVisibility(std::span<Renderable> renderables, uint32_t changedViews);
    std::vector<View> views_;
    std::vector<CachedCaster> casters_;
};
