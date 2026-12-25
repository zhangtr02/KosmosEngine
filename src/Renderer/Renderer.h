#pragma once

#include "Core/CameraSettings.h"
#include "Core/SceneRenderSettings.h"
#include "RenderQueue.h"
#include "Renderer/FrameGraph/FrameGraph.h"
#include "Renderer/Lighting/LightClusters.h"
#include "Renderer/Lighting/Shadow.h"
#include "Renderer/PostProcess/Exposure.h"
#include "Renderer/Profiling/FrameProfiler.h"
#include "Renderer/Resources/GpuModelCache.h"
#include "Renderer/Vulkan/VulkanContext.h"
#include "Renderer/Vulkan/VulkanPipelines.h"
#include "Renderer/Vulkan/VulkanSwapchain.h"
#include "RendererSettings.h"
#include <functional>
#include <optional>
#include <utility>

struct GLFWwindow;
struct IrradianceSH;
class TextureLoader;

struct OverlayTarget
{
    VkInstance instance;
    VkPhysicalDevice physicalDevice;
    VkDevice device;
    uint32_t queueFamily;
    VkQueue queue;
    VkFormat format;
    uint32_t imageCount;
};

class Renderer
{
  public:
    explicit Renderer(GLFWwindow* window);
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    RendererSettings settings;
    bool supportsMsaa(uint32_t samples) const
    {
        return samples == 1 || ((samples == 2 || samples == 4) && (supportedSamples_ & samples));
    }
    bool supportsGpuDriven() const { return context_.maxIndirectDraws != 0; }
    const FrameProfile& lastFrame() const { return profiler_.lastFrame(); }
    const SceneRenderSettings& sceneDefaults() const { return sceneDefaults_; }
    void resetSceneHistory();
    OverlayTarget overlayTarget() const;
    void uploadModel(ModelId id, ImportedModel& model, TextureLoader& textures,
                     const ImportProgress& progress = {});
    bool releaseModel(ModelId id) { return models_.release(id); }
    std::unique_lock<std::mutex> lockQueues() { return std::unique_lock(context_.queueMutex); }
    void draw(const RenderScene& input, const SceneRenderSettings& rendering,
              const CameraView& cameraView, VkRect2D viewport,
              const std::function<void(VkCommandBuffer)>& overlay = {},
              std::optional<VkOffset2D> pickPixel = {});
    // Viewport-local pixel in, stable object ID out. Zero is background.
    std::optional<uint32_t> takePickResult();

  private:
    static constexpr VkImageUsageFlags msaaColorUsage =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
    static constexpr VkExtent2D shadowExtent{shadowMapSize, shadowMapSize};
    static constexpr VkExtent2D pointShadowExtent{512, 512};

    struct GpuCulling
    {
        VkPipelineLayout layout{};
        VkPipeline pipeline{}, compactPipeline{};
        VulkanBuffer inputs, commands, stats, batches;
        VkDeviceSize inputBytes{}, commandBytes{}, statsBytes{}, batchBytes{};
        uint32_t batchCount{};
        std::span<const glm::uvec2> groups;
        uint32_t count{};
    };
    struct HistoryImage
    {
        VulkanImage image;
        VkImageView attachment{}; // Only mip 0 is rendered, resolved and postprocessed.
    };
    struct ReflectionHistory
    {
        HistoryImage current, previous;
        uint32_t mipLevels{};
        glm::mat4 viewProjection{1.0f};
        glm::vec3 position{}, forward{};
        std::vector<ModelId> models;
    };
    void createEnvironment();
    VulkanBuffer createIrradianceBuffer(const IrradianceSH& sh);
    VulkanImage precomputeEnvironment(const char* shaderFilename, VkExtent2D extent,
                                      uint32_t mipLevels = 1, bool sheen = false);
    void createDescriptors();
    void writeSampledImage(VkDescriptorSet set, uint32_t binding, VkImageView view,
                           VkSampler sampler);
    VkSampler materialSampler(GpuModel& model, const TextureSampler& state);
    void createMaterialTable(GpuModel& model, const ModelScene& scene,
                             const UploadCommands& upload);
    void createModelDescriptors(GpuModel& model, const ModelScene& scene,
                                const UploadCommands& upload);
    void createShadowResources();
    void createPipeline(PipelineType type);
    void configureRenderTargets(VkExtent2D size, VkSampleCountFlagBits samples);
    void preparePicking(const RenderQueue& draws);
    void destroyRenderTargets();
    void createSwapchain();
    void destroy();
    void ensureStorageBuffer(VulkanBuffer& buffer, VkDeviceSize& capacity, VkDeviceSize bytes,
                             uint32_t binding, VkMemoryPropertyFlags memory,
                             VkBufferUsageFlags extraUsage = 0);
    void* mapStorageBuffer(VulkanBuffer& buffer, VkDeviceSize& capacity, VkDeviceSize bytes,
                           uint32_t binding, bool hasData);
    void prepareCulling(RenderQueue& draws, bool hasDepth);
    void recordCulling(const glm::mat4& viewProjection);
    void collectCulling();
    void uploadLights(std::span<const GpuLight> lights);
    void uploadPose(std::span<const PreparedInstance> instances, size_t jointCount,
                    size_t morphCount, size_t materialCount);
    std::vector<PreparedInstance> prepareInstances(std::span<const ModelInstance> instances);
    void prepareTargets(VkRect2D& viewport, bool meterExposure);
    void prepareReflections(GpuScene& scene, std::span<const ModelInstance> instances,
                            bool enabled);
    void destroyReflections();
    void recordForward(const RenderQueue& draws, const VulkanImage& hdr, VkImageView depthView,
                       VkImageView msaaView);
    void recordPostprocess(uint32_t imageIndex, VkRect2D region,
                           const std::function<void(VkCommandBuffer)>& overlay);
    void submitAndPresent(uint32_t imageIndex, bool suboptimal, bool meterExposure);
    void recordGeometry(std::span<const DrawItem> draws, PipelineType type, int shadowView = -1,
                        VkPipeline opaqueDepth = VK_NULL_HANDLE);
    void recordDepth(std::span<const DrawItem> draws, DepthPass type, uint32_t layer,
                     VkImageView cameraDepth = VK_NULL_HANDLE,
                     VkImageView surface = VK_NULL_HANDLE);
    void recordPicking(const RenderQueue& draws, VkImageView idsView, VkImageView depthView);
    void recordPickCopy(VkImage ids, VkOffset2D pixel);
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
    void recordFrame(uint32_t imageIndex, const RenderQueue& draws, VkRect2D viewport, bool bloom,
                     bool meterExposure, const GpuScene& scene, const ShadowUpdates& shadows,
                     const std::function<void(VkCommandBuffer)>& overlay);

    GLFWwindow* window_;
    VulkanContext context_;
    TexturePool texturePool_{context_};
    VulkanSwapchain swapchain_{context_};
    VulkanPipelines pipelines_{context_};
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
    ShadowCache shadowCache_;
    GpuCulling culling_;
    VkPipeline meteringPipeline_{};
    VulkanBuffer exposureReadback_;
    void* exposureMapped_{};
    uint32_t cameraHistoryId_ = 0;
    Exposure exposure_;
    VulkanImage colorLut_;
    WhiteBalance lutWhiteBalance_;
    bool exposurePending_ = false;
    VulkanImage transmissionBackground_;
    VulkanBuffer pickReadback_;
    bool pickPending_ = false;
    VkExtent2D halfExtent_{};
    VkDescriptorSet hiZSet_{};
    VkDescriptorSet ssrSet_{};
    ReflectionHistory reflections_;
    VkDescriptorSet screenSet_{};
    GpuTextureCache textures_{context_};
    GpuModelCache models_{context_, textures_};
    SceneRenderSettings sceneDefaults_;
    VulkanImage environment_;
    VulkanBuffer irradiance_;
    VulkanImage prefilteredEnvironment_;
    VulkanImage prefilteredSheen_;
    VulkanImage brdfLut_;
    VkSampler environmentSampler_{};
    VkSampler clampSampler_{};
    VkSampler linearMipSampler_{};
    VkSampler sampler_{};
    VkDescriptorPool descriptorPool_{};
    VkDescriptorSet frameSet_{};
    std::array<VkDescriptorSet, 2> transmissionSets_{};
    VkDescriptorSet postprocessSet_{};
    VkCommandPool commandPool_{};
    VkCommandBuffer commandBuffer_{};
    VulkanBuffer sceneBuffer_;
    LightClusters clusters_;
    VulkanBuffer lightBuffer_;
    VkDeviceSize lightBufferSize_{};
    VulkanBuffer clusterBuffer_;
    VkDeviceSize clusterBufferSize_{};
    VulkanBuffer jointBuffer_;
    VkDeviceSize jointBufferSize_{};
    VulkanBuffer emptyGeometryBuffer_;
    VulkanBuffer morphWeightBuffer_;
    VkDeviceSize morphWeightBufferSize_{};
    VulkanBuffer materialBuffer_;
    VkDeviceSize materialBufferSize_{};
    void* sceneMapped_{};
    VkSemaphore acquired_{};
    VkFence frameFence_{};
    FrameProfiler profiler_;
    int framebufferWidth_ = 0, framebufferHeight_ = 0;
    bool resized_ = false;
};
