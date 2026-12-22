#pragma once

#include "Exposure.h"
#include "FrameProfiler.h"
#include "LightClusters.h"
#include "RenderQueue.h"
#include "RenderSettings.h"
#include "Scene/SceneRenderSettings.h"
#include "Shadow.h"
#include "TexturePool.h"
#include "Vulkan/VulkanContext.h"
#include <functional>
#include <optional>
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
    bool supportsMsaa(uint32_t samples) const
    {
        return samples == 1 || ((samples == 2 || samples == 4) && (supportedSamples_ & samples));
    }
    bool supportsGpuDriven() const { return context_.maxIndirectDraws != 0; }
    const FrameProfile& lastFrame() const { return profiler_.lastFrame(); }
    const SceneRenderSettings& sceneDefaults() const { return sceneDefaults_; }
    void resetSceneHistory();
    OverlayTarget overlayTarget() const;
    ModelHandle uploadModel(Model&& model, const ImportProgress& progress = {});
    bool releaseModel(ModelId id);
    std::unique_lock<std::mutex> lockQueues() { return std::unique_lock(context_.queueMutex); }
    void draw(std::span<const ModelInstance> instances, const SceneRenderSettings& rendering,
              const glm::mat4& view, const glm::vec3& cameraPosition, float nearPlane,
              VkRect2D viewport, const std::function<void(VkCommandBuffer)>& overlay = {},
              std::optional<VkOffset2D> pickPixel = {});
    // Viewport-local pixel in, stable object ID out. Zero is background.
    std::optional<uint32_t> takePickResult();

  private:
    static constexpr VkFormat objectIdFormat = VK_FORMAT_R32_UINT;
    static constexpr VkFormat hiZFormat = VK_FORMAT_R32_SFLOAT;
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
        Bindless,
        StandardMasked,
        Transparent,
        Picking,
        Depth,
        Surface,
        BindlessSurface,
        Ssao,
        HiZ,
        Ssr,
        Bloom,
        Postprocess
    };
    // Both SSAO and Bloom run an initial pass followed by two separable blur passes.
    struct ScreenFilter
    {
        VkPipeline pipeline{};
        std::array<VkDescriptorSet, 3> sets{};
    };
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
        VulkanBuffer standardMaterials;
        VkDescriptorSet materialTable{};
        std::vector<uint8_t> indexedMaterials;
        VkDeviceSize textureBytes{};
    };
    struct ModelSlot
    {
        uint32_t generation = 1;
        std::optional<ModelResources> resources;
        bool pendingDestroy = false;

        bool live(uint32_t expected) const
        {
            return resources && !pendingDestroy && generation == expected;
        }
    };
    VulkanImage createTexture(const TextureSource& source, const UploadCommands& upload);
    void createEnvironment();
    VulkanBuffer createIrradianceBuffer(const IrradianceSH& sh);
    VulkanImage precomputeEnvironment(const char* shaderFilename, VkExtent2D extent,
                                      uint32_t mipLevels = 1, bool sheen = false);
    void createDescriptors();
    void writeSampledImage(VkDescriptorSet set, uint32_t binding, VkImageView view,
                           VkSampler sampler);
    VkSampler materialSampler(ModelResources& model, const TextureSampler& state);
    void createMaterialTable(ModelResources& model, const ModelScene& scene,
                             const UploadCommands& upload);
    void createModelDescriptors(ModelResources& model, const ModelScene& scene,
                                const UploadCommands& upload);
    void destroyModel(ModelResources& model);
    void collectModels(std::span<const ModelInstance> instances);
    void createShadowResources();
    void createPipeline(PipelineType type);
    using TopologyPipelines = std::array<VkPipeline, static_cast<size_t>(PrimitiveTopology::Count)>;
    TopologyPipelines& geometryPipelines(PipelineType type);
    void destroyPipelines(TopologyPipelines& pipelines);
    void configureRenderTargets(VkExtent2D size, VkSampleCountFlagBits samples);
    void preparePicking(const RenderQueue& draws);
    void destroyRenderTargets();
    void createSwapchain();
    void destroySwapchain();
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
    void uploadPose(std::span<const RenderInstance> instances, size_t jointCount, size_t morphCount,
                    size_t materialCount);
    std::vector<RenderInstance> prepareInstances(std::span<const ModelInstance> instances);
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
    void recordFrame(uint32_t imageIndex, const RenderQueue& draws, VkRect2D viewport, bool bloom,
                     bool meterExposure, const GpuScene& scene, const ShadowUpdates& shadows,
                     const std::function<void(VkCommandBuffer)>& overlay);

    GLFWwindow* window_;
    VulkanContext context_;
    TexturePool texturePool_{context_};
    VkSwapchainKHR swapchain_{};
    VkFormat format_{};
    VkExtent2D extent_{};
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
    Exposure exposure_;
    VulkanImage colorLut_;
    WhiteBalance lutWhiteBalance_;
    bool exposurePending_ = false;
    VulkanImage transmissionBackground_;
    VulkanBuffer pickReadback_;
    bool pickPending_ = false;
    VkExtent2D halfExtent_{};
    ScreenFilter ssao_;
    VkPipeline hiZPipeline_{};
    VkDescriptorSet hiZSet_{};
    VkDescriptorSetLayout ssrDescriptorLayout_{};
    VkDescriptorSet ssrSet_{};
    VkPipelineLayout ssrPipelineLayout_{};
    VkPipeline ssrPipeline_{};
    ReflectionHistory reflections_;
    VkDescriptorSetLayout screenLayout_{};
    VkDescriptorSet screenSet_{};
    ScreenFilter bloom_;
    std::vector<ModelSlot> models_;
    std::mutex modelsMutex_;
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
    VkDescriptorSetLayout descriptorLayout_{};
    VkDescriptorSetLayout materialTableLayout_{};
    VkDescriptorSetLayout frameLayout_{};
    VkDescriptorPool descriptorPool_{};
    VkDescriptorSet frameSet_{};
    std::array<VkDescriptorSet, 2> transmissionSets_{};
    VkPipelineLayout pipelineLayout_{};
    TopologyPipelines meshPipelines_{}; // Full material extensions and transmission.
    TopologyPipelines standardPipelines_{};
    TopologyPipelines bindlessPipelines_{};
    TopologyPipelines maskedPipelines_{};
    TopologyPipelines transparentPipelines_{};
    TopologyPipelines pickingPipelines_{};
    TopologyPipelines depthPipelines_{};
    TopologyPipelines surfacePipelines_{};
    TopologyPipelines bindlessSurfacePipelines_{};
    VkPipeline opaqueSunDepth_{};
    VkDescriptorSetLayout filterDescriptorLayout_{};
    VkPipelineLayout filterPipelineLayout_{};
    VkDescriptorSetLayout postprocessDescriptorLayout_{};
    VkDescriptorSet postprocessSet_{};
    VkPipelineLayout postprocessPipelineLayout_{};
    VkPipeline postprocessPipeline_{};
    std::vector<VkImage> images_;
    std::vector<VkImageView> views_;
    // Presentation semaphores belong to images, not frames in flight.
    std::vector<VkSemaphore> rendered_;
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
    bool resized_ = false;
};
