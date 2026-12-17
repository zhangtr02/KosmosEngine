#pragma once

#include "FrameProfiler.h"
#include "RenderQueue.h"
#include "RenderSettings.h"
#include "Shadow.h"
#include "Vulkan/VulkanContext.h"
#include <functional>
#include <utility>

struct GLFWwindow;
struct IrradianceSH;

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

    RenderSettings settings;
    const FrameProfile& lastFrame() const { return profiler_.lastFrame(); }
    void resetSettings() { settings = defaultSettings_; }
    OverlayTarget overlayTarget() const;
    ModelHandle uploadModel(Model&& model, const ImportProgress& progress = {});
    std::unique_lock<std::mutex> lockQueues() { return std::unique_lock(context_.queueMutex); }
    void draw(std::span<const ModelInstance> scene, const glm::mat4& view,
              const glm::vec3& cameraPosition, float nearPlane, VkRect2D viewport,
              const std::function<void(VkCommandBuffer)>& overlay = {},
              std::optional<VkOffset2D> pickPixel = {});
    // Viewport-local pixel in, one-based scene index out. Zero is background.
    std::optional<uint32_t> takePickResult();

  private:
    static constexpr VkFormat objectIdFormat = VK_FORMAT_R32_UINT;
    static constexpr VkFormat hdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
    static constexpr VkFormat aoFormat =
        VK_FORMAT_R16G16_SFLOAT; // Visibility and linear view depth.
    static constexpr VkImageUsageFlags msaaColorUsage =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
    static constexpr VkExtent2D shadowExtent{shadowMapSize, shadowMapSize};
    static constexpr VkExtent2D pointShadowExtent{512, 512};

    enum class PipelineType
    {
        Mesh,
        Standard,
        StandardMasked,
        Transparent,
        Picking,
        Depth,
        Ssao,
        Bloom,
        Postprocess
    };
    // Both SSAO and Bloom run an initial pass followed by two separable blur passes.
    struct ScreenFilter
    {
        VkPipeline pipeline{};
        std::array<VkDescriptorSet, 3> sets{};
        std::array<VulkanImage, 2> images{};
    };
    struct ModelResources
    {
        VulkanBuffer vertices;
        VulkanBuffer indices;
        VulkanBuffer geometryData;
        VulkanImage environment;
        VulkanBuffer irradiance;
        std::vector<VulkanImage> textures;
        std::vector<std::pair<TextureSampler, VkSampler>> samplers;
        std::vector<Material> materials;
        std::vector<Draw> draws;
        VkDescriptorPool pool{};
        std::vector<VkDescriptorSet> sets;
    };
    VulkanImage createTexture(const TextureSource& source, const UploadCommands& upload);
    void createEnvironment();
    VulkanBuffer createIrradianceBuffer(const IrradianceSH& sh);
    VulkanImage precomputeEnvironment(const char* shaderFilename, VkExtent2D extent,
                                      uint32_t mipLevels = 1, bool sheen = false);
    void createDescriptors();
    void writeSampledImage(VkDescriptorSet set, uint32_t binding, VkImageView view,
                           VkSampler sampler);
    void createModelDescriptors(ModelResources& model);
    void destroyModel(ModelResources& model);
    void createShadowResources();
    void createPipeline(PipelineType type);
    using TopologyPipelines = std::array<VkPipeline, static_cast<size_t>(PrimitiveTopology::Count)>;
    TopologyPipelines& geometryPipelines(PipelineType type);
    void destroyPipelines(TopologyPipelines& pipelines);
    void createRenderTargets(VkExtent2D size, VkSampleCountFlagBits samples);
    void prepareFilter(ScreenFilter& filter, PipelineType type, VkImageView source,
                       VkSampler sampler);
    void prepareSsao();
    void preparePicking(const RenderQueue& draws);
    void preparePostprocess(bool bloom);
    void destroyRenderTargets();
    void createSwapchain();
    void destroySwapchain();
    void destroy();
    void* mapPoseBuffer(VulkanBuffer& buffer, VkDeviceSize& capacity, VkDeviceSize bytes,
                        uint32_t binding, bool hasData);
    void uploadPose(std::span<const RenderInstance> instances, size_t jointCount, size_t morphCount,
                    size_t materialCount);
    std::vector<RenderInstance> prepareInstances(std::span<const ModelInstance> instances);
    void prepareTargets(VkRect2D& viewport, bool meterExposure);
    void recordForward(const RenderQueue& draws, bool ssao);
    void preparePostprocessInputs(uint32_t imageIndex, bool picking, bool meterExposure);
    void recordPostprocess(uint32_t imageIndex, const RenderQueue& draws, VkRect2D region,
                           const std::function<void(VkCommandBuffer)>& overlay);
    void submitAndPresent(uint32_t imageIndex, bool suboptimal, bool meterExposure);
    void recordGeometry(std::span<const DrawItem> draws, PipelineType type, int shadowView = -1,
                        VkPipeline opaqueDepth = VK_NULL_HANDLE);
    void recordDepth(std::span<const DrawItem> draws, DepthPass type,
                     std::span<const glm::mat4> projections = {});
    void recordPicking(const RenderQueue& draws);
    void recordPickCopy(VkOffset2D pixel);
    void recordTransmissionBackground();
    void updateColorLut();
    void createExposureMeter();
    void updateExposure(bool enabled);
    void recordExposureMeter();
    void recordFilter(const ScreenFilter& filter, glm::vec4 parameters);
    void recordFrame(uint32_t imageIndex, const RenderQueue& draws, VkRect2D viewport, bool bloom,
                     bool meterExposure, glm::vec4 aoProjection, const ShadowUpdates& shadows,
                     const std::function<void(VkCommandBuffer)>& overlay);

    GLFWwindow* window_;
    VulkanContext context_;
    VkSwapchainKHR swapchain_{};
    VkFormat format_{};
    VkExtent2D extent_{};
    VkExtent2D sceneExtent_{};
    VkFormat depthFormat_{};
    VkSampleCountFlagBits msaaSamples_ = VK_SAMPLE_COUNT_1_BIT;
    VkSampleCountFlagBits sceneSamples_ = VK_SAMPLE_COUNT_1_BIT;
    VulkanImage depth_;
    VulkanImage shadowMap_;
    std::array<VkImageView, RenderSettings::maxShadowCascades> shadowLayers_{};
    VulkanImage pointShadowMap_;
    VulkanImage spotShadowMap_;
    std::array<VkImageView, 6> pointShadowFaces_{};
    VkSampler shadowSampler_{};
    ShadowCache shadowCache_;
    VulkanImage hdrColor_;
    VkPipeline meteringPipeline_{};
    VulkanBuffer exposureReadback_;
    void* exposureMapped_{};
    Exposure exposure_;
    VulkanImage colorLut_;
    WhiteBalance lutWhiteBalance_;
    bool exposurePending_ = false;
    VulkanImage transmissionBackground_;
    VulkanImage msaaColor_;
    VulkanImage objectIds_;
    VulkanImage pickingDepth_;
    VulkanBuffer pickReadback_;
    bool pickPending_ = false;
    VkExtent2D halfExtent_{};
    VulkanImage aoDepth_;
    ScreenFilter ssao_;
    ScreenFilter bloom_;
    std::vector<ModelResources> models_;
    std::mutex modelsMutex_;
    RenderSettings defaultSettings_;
    VulkanImage environment_;
    VulkanBuffer irradiance_;
    VulkanImage prefilteredEnvironment_;
    VulkanImage prefilteredSheen_;
    VulkanImage brdfLut_;
    VkSampler environmentSampler_{};
    VkSampler clampSampler_{};
    VkSampler transmissionSampler_{};
    VkSampler sampler_{};
    VkDescriptorSetLayout descriptorLayout_{};
    VkDescriptorSetLayout jointLayout_{};
    VkDescriptorPool descriptorPool_{};
    VkDescriptorSet jointSet_{};
    std::array<VkDescriptorSet, 2> transmissionSets_{};
    VkPipelineLayout pipelineLayout_{};
    TopologyPipelines meshPipelines_{}; // Full material extensions and transmission.
    TopologyPipelines standardPipelines_{};
    TopologyPipelines maskedPipelines_{};
    TopologyPipelines transparentPipelines_{};
    TopologyPipelines pickingPipelines_{};
    TopologyPipelines depthPipelines_{};
    VkPipeline opaqueSunDepth_{};
    VkDescriptorSetLayout filterDescriptorLayout_{};
    VkPipelineLayout filterPipelineLayout_{};
    VkDescriptorSetLayout postprocessDescriptorLayout_{};
    VkDescriptorSet postprocessSet_{};
    VkImageView boundBloomView_{};
    VkPipelineLayout postprocessPipelineLayout_{};
    VkPipeline postprocessPipeline_{};
    std::vector<VkImage> images_;
    std::vector<VkImageView> views_;
    // Presentation semaphores belong to images, not frames in flight.
    std::vector<VkSemaphore> rendered_;
    VkCommandPool commandPool_{};
    VkCommandBuffer commandBuffer_{};
    VulkanBuffer sceneBuffer_;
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
    bool resized_ = false;
};
