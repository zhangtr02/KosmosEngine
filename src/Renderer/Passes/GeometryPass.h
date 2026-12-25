#pragma once

#include "Renderer/Scene/RenderQueue.h"
#include "Renderer/Vulkan/VulkanPipelines.h"

class FrameContext;
struct RendererSettings;

// Shared direct and indirect draw recording for depth, forward and picking.
class GeometryPass
{
  public:
    GeometryPass(FrameContext& frame, VulkanPipelines& pipelines, const RendererSettings& settings,
                 const VulkanContext& context)
        : frame_(frame), pipelines_(pipelines), settings_(settings), context_(context)
    {
    }
    void record(std::span<const DrawItem> draws, PipelineType type, int shadowView = -1,
                VkPipeline opaqueDepth = VK_NULL_HANDLE) const;

  private:
    FrameContext& frame_;
    VulkanPipelines& pipelines_;
    const RendererSettings& settings_;
    const VulkanContext& context_;
};
