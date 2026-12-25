#pragma once

#include "Core/Rendering/SceneRenderSettings.h"
#include "Renderer/RendererSettings.h"
#include "Renderer/Scene/RenderScene.h"
#include "Renderer/ShaderTypes.h"
#include "Renderer/Vulkan/VulkanContext.h"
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

struct IrradianceSH;
class Environment
{
  public:
    explicit Environment(VulkanContext& context) : context_(context) {}
    void initialize(VkCommandBuffer command, SceneRenderSettings& defaults);
    void destroy();
    VulkanBuffer createIrradianceBuffer(const IrradianceSH& sh) const;

    VkSampler sampler{};
    VulkanBuffer irradiance;
    VulkanImage prefiltered, sheen, brdfLut;

  private:
    VulkanContext& context_;
    VulkanImage panorama_;
    VulkanImage precompute(VkCommandBuffer command, const char* shaderFilename, VkExtent2D extent,
                           uint32_t mipLevels = 1, bool forSheen = false);
};
