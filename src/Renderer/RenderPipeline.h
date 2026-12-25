#pragma once

#include "Frame/FrameContext.h"
#include "Frame/FrameHistory.h"
#include "FrameGraph/FrameGraph.h"
#include "Lighting/Environment.h"
#include "Lighting/Shadow.h"
#include "Passes/GeometryPass.h"
#include "Passes/GpuCulling.h"
#include "Passes/PickingPass.h"
#include "Resources/GpuModel.h"
#include "Resources/GpuSampler.h"
#include "Vulkan/VulkanSwapchain.h"
#include <functional>

class JobSystem;

// CPU draw data borrows the source scene until recording ends. Do not resize the
// instance or renderable arrays after building queues that point into them.
struct PreparedFrame
{
    PreparedFrame() = default;
    PreparedFrame(const PreparedFrame&) = delete;
    PreparedFrame& operator=(const PreparedFrame&) = delete;

    GpuScene scene{};
    std::vector<PreparedInstance> instances;
    std::vector<Renderable> renderables;
    ShadowUpdates shadows;
    RenderQueue draws;
    bool meterExposure = false;
};

class RenderPipeline
{
  public:
    RenderPipeline(VulkanContext& context, FrameContext& frame, FrameHistory& history,
                   const Environment& environment, const VulkanSwapchain& swapchain,
                   const RendererSettings& settings, JobSystem& jobs)
        : context_(context), frame_(frame), history_(history), environment_(environment),
          swapchain_(swapchain), settings_(settings), jobs_(jobs)
    {
    }
    void initialize(const WhiteBalance& balance);
    void destroy();
    void swapchainChanged(VkFormat previous);
    void prepareTargets(VkRect2D& viewport, bool meterExposure, const WhiteBalance& balance);
    void prepare(PreparedFrame& prepared);
    void record(const PreparedFrame& prepared, VkRect2D region,
                const std::function<void(VkCommandBuffer)>& overlay);
    void collectCullingStats() { culling_.collect(frame_.profiler.current); }
    void resetPicking() { picking_.reset(); }
    std::optional<uint32_t> takePickResult() { return picking_.takeResult(frame_); }
    bool supportsMsaa(uint32_t samples) const
    {
        return samples == 1 || ((samples == 2 || samples == 4) && (supportedSamples_ & samples));
    }
    void createModelDescriptors(GpuModel& model, const ModelScene& scene,
                                const UploadCommands& upload);

  private:
    static constexpr VkImageUsageFlags msaaColorUsage =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
    static constexpr VkExtent2D shadowExtent{shadowMapSize, shadowMapSize};
    static constexpr VkExtent2D pointShadowExtent{512, 512};

    void createDescriptors();
    void writeSampledImage(VkDescriptorSet set, uint32_t binding, VkImageView view,
                           VkSampler sampler);
    void createShadowResources();
    void createPipeline(PipelineType type);
    void configureRenderTargets(VkExtent2D size, VkSampleCountFlagBits samples);
    void destroyRenderTargets();
    void recordForward(const RenderQueue& draws, const VulkanImage& hdr, VkImageView depthView,
                       VkImageView msaaView);
    void recordPostprocess(uint32_t imageIndex, VkRect2D region,
                           const std::function<void(VkCommandBuffer)>& overlay);
    void recordDepth(std::span<const DrawItem> draws, DepthPass type, uint32_t layer,
                     VkImageView cameraDepth = VK_NULL_HANDLE,
                     VkImageView surface = VK_NULL_HANDLE);
    void recordTransmissionBackground(VkImage hdr);
    void updateColorLut(const WhiteBalance& balance);
    void createExposureMeter();
    void updateExposure(bool enabled);
    void recordExposureMeter();
    void recordFullscreen(VkPipeline pipeline, VkPipelineLayout layout, VkDescriptorSet input,
                          VkImageView target, VkExtent2D extent,
                          const glm::vec4* parameters = nullptr);
    FrameGraph::Texture addFilter(FrameGraph& graph, const char* name, const ScreenFilter& filter,
                                  FrameGraph::Texture input, VkFormat format, VkSampler sampler,
                                  glm::vec4 parameters);
    FrameGraph::Texture addReflections(FrameGraph& graph, FrameGraph::Texture cameraDepth,
                                       FrameGraph::Texture surface);

    VulkanContext& context_;
    FrameContext& frame_;
    FrameHistory& history_;
    const Environment& environment_;
    const VulkanSwapchain& swapchain_;
    const RendererSettings& settings_;
    JobSystem& jobs_;

    TexturePool texturePool_{context_};
    VulkanPipelines pipelines_{context_};
    GeometryPass geometry_{frame_, pipelines_, settings_, context_};
    GpuCulling culling_;
    PickingPass picking_;
    VkExtent2D sceneExtent_{};
    VkFormat depthFormat_{};
    VkSampleCountFlags supportedSamples_ = VK_SAMPLE_COUNT_1_BIT;
    VkSampleCountFlagBits sceneSamples_ = VK_SAMPLE_COUNT_1_BIT;
    VulkanImage shadowMap_;
    std::array<VkImageView, SceneRenderSettings::maxShadowCascades> shadowLayers_{};
    VulkanImage pointShadowMap_;
    VulkanImage spotShadowMap_;
    std::array<VkImageView, 6> pointShadowFaces_{};
    VkSampler shadowSampler_{};
    VkPipeline meteringPipeline_{};
    VulkanBuffer exposureReadback_;
    VulkanImage colorLut_;
    WhiteBalance lutWhiteBalance_;
    VulkanImage transmissionBackground_;
    VkExtent2D halfExtent_{};
    VkDescriptorSet hiZSet_{};
    VkDescriptorSet ssrSet_{};
    VkDescriptorSet screenSet_{};
    VkSampler clampSampler_{};
    VkSampler linearMipSampler_{};
    GpuSamplerCache samplers_{context_};
    VkDescriptorPool descriptorPool_{};
    std::array<VkDescriptorSet, 2> transmissionSets_{};
    VkDescriptorSet postprocessSet_{};
};
