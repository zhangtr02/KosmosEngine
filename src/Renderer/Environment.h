#pragma once

#include "RenderSettings.h"
#include "RenderTypes.h"
#include "Scene/SceneRenderSettings.h"
#include "ShaderTypes.h"
#include <vector>

struct SceneLights
{
    std::vector<GpuLight> local;
    bool directionalShadow = false;
    int localShadow = -1;
};

SceneLights prepareLights(GpuScene& scene, std::span<const ModelInstance> instances,
                          const SceneRenderSettings& rendering, const RenderSettings& settings,
                          float exposure);
