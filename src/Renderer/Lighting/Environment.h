#pragma once

#include "Core/SceneRenderSettings.h"
#include "Renderer/RenderScene.h"
#include "Renderer/RendererSettings.h"
#include "Renderer/ShaderTypes.h"
#include <span>
#include <vector>

struct SceneLights
{
    std::vector<GpuLight> local;
    bool directionalShadow = false;
    int localShadow = -1;
};

SceneLights prepareLights(GpuScene& scene, std::span<const LightInstance> instances,
                          const SceneRenderSettings& rendering, const RendererSettings& settings,
                          float exposure);
