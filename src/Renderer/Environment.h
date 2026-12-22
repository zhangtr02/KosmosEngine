#pragma once

#include "RenderTypes.h"
#include "ShaderTypes.h"
#include <vector>

struct SceneLights
{
    std::vector<GpuLight> local;
    bool directionalShadow = false;
    int localShadow = -1;
};

SceneLights prepareLights(GpuScene& scene, std::span<const ModelInstance> instances,
                          const RenderSettings& settings, float exposure);
