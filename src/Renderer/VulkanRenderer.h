#pragma once

#include "ColorGrading.h"
#include "Exposure.h"
#include "FrameProfiler.h"
#include "Model.h"
#include <array>
#include <functional>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <utility>
#include <vector>
#include <vulkan/vulkan.h>

struct GLFWwindow;
struct IrradianceSH;

struct ModelHandle
{
    size_t index;
    ModelBounds bounds;
    glm::vec3 center;
    float radius;
    std::shared_ptr<const ModelScene> scene;
};

struct ModelInstance
{
    ModelHandle model;
    glm::mat4 transform{1.0f};
    bool selected = false;
    const ModelPose* pose = nullptr;
    uint32_t materialVariant = defaultMaterialVariant;

    glm::mat4 nodeTransform(uint32_t node) const
    {
        return transform * (pose ? pose->world[node] : model.scene->restWorld[node]);
    }

    bool nodeVisible(uint32_t node) const
    {
        return pose ? pose->visibility[node] != 0 : model.scene->restVisibility[node] != 0;
    }
};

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

struct RenderSettings
{
    static constexpr int maxShadowCascades = 4;

    float verticalFovDegrees = 45.0f;
    ExposureSettings exposure;
    glm::vec3 sunDirection{0.65f, -1.0f, 0.15f}; // Light rays in environment space.
    glm::vec3 sunColor{0.955f, 0.828f, 0.768f};
    WhiteBalance whiteBalance;
    float bloomStrength = 0.05f;
    float bloomThreshold = 1.0f;
    float diffuseIblStrength = 1.0f;
    float specularIblStrength = 1.0f;
    float shadowBias = 0.001f;         // World-space distance.
    float shadowNormalBias = 1.0f;    // Multiple of a shadow texel at the receiver.
    float shadowDistance = 0.0f;      // Directional shadow distance. Zero fits the scene.
    float shadowSplitLambda = 0.8f;   // Uniform (0) to logarithmic (1).
    int shadowCascades = 4;
    float emissiveStrength = 1.0f; // Global multiplier on the authored material emission.
    float sunIntensity = 100000.0f;   // Lux.
    float environmentIntensity = 6000.0f; // Lux for an HDR sample of 1.
    float environmentRotationDegrees = 0.0f; // Yaw around world +Y.
    float shadowFilterRadius = 1.0f; // Approximate shadow-map texels.
    bool bloom = true;
    bool diffuseIbl = true;
    bool specularIbl = true;
    bool ambientOcclusion = true;
    bool ssao = true;
    bool shadows = true;
    bool shadowPcf = true;
    bool msaa = true;
    bool emissive = true;
};

class VulkanRenderer
{
  public:
    explicit VulkanRenderer(GLFWwindow* window);
    ~VulkanRenderer();
    VulkanRenderer(const VulkanRenderer&) = delete;
    VulkanRenderer& operator=(const VulkanRenderer&) = delete;

    RenderSettings settings;
    const FrameProfile& lastFrame() const { return profiler_.lastFrame(); }
    void resetSettings() { settings = defaultSettings_; }
    OverlayTarget overlayTarget() const;
    ModelHandle uploadModel(Model&& model, const ImportProgress& progress = {});
    std::unique_lock<std::mutex> lockQueues() { return std::unique_lock(queueMutex_); }
    void draw(std::span<const ModelInstance> scene, const glm::mat4& view,
              const glm::vec3& cameraPosition, float nearPlane, VkRect2D viewport,
              const std::function<void(VkCommandBuffer)>& overlay = {},
              std::optional<VkOffset2D> pickPixel = {});
    // Viewport-local pixel in, one-based scene index out. Zero is background.
    std::optional<uint32_t> takePickResult();

  private:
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
    enum class DepthPass
    {
        Camera,
        Directional,
        Point,
        Spot
    };
    struct Buffer
    {
        VkBuffer handle{};
        VkDeviceMemory memory{};
    };
    struct Image
    {
        VkImage handle{};
        VkDeviceMemory memory{};
        VkImageView view{};
        VkFormat format{};
    };
    // Both SSAO and Bloom run an initial pass followed by two separable blur passes.
    struct ScreenFilter
    {
        VkPipeline pipeline{};
        std::array<VkDescriptorSet, 3> sets{};
        std::array<Image, 2> images{};
    };
    struct ModelResources
    {
        Buffer vertices;
        Buffer indices;
        Buffer geometryData;
        Image environment;
        Buffer irradiance;
        std::vector<Image> textures;
        std::vector<std::pair<TextureSampler, VkSampler>> samplers;
        std::vector<Material> materials;
        std::vector<Draw> draws;
        VkDescriptorPool pool{};
        std::vector<VkDescriptorSet> sets;
    };
    struct UploadCommands
    {
        VkDevice device;
        VkCommandPool pool{};
        VkCommandBuffer command{};
        VkFence fence{};
        ~UploadCommands();
    };
    struct RenderInstance
    {
        const ModelInstance* source;
        uint32_t objectId;
        uint32_t jointOffset;
        uint32_t morphOffset;
        uint32_t materialOffset;
        std::span<const glm::mat4> joints;
        std::span<const float> weights;
        std::span<const MaterialValues> materials;
    };
    struct DrawItem
    {
        const RenderInstance* instance;
        const ModelResources* model;
        const Draw* part;
        float viewDepth{};
    };
    struct FrameDraws
    {
        uint32_t culled = 0;
        std::vector<DrawItem> opaque;
        std::vector<DrawItem> transmissive;
        std::vector<DrawItem> blended;
        std::vector<DrawItem> shadowCasters;
        bool needsTransmissionBackground = false;
        uint32_t selectedId = 0;
        std::optional<VkOffset2D> pickPixel;

        bool needsPicking() const { return selectedId != 0 || pickPixel.has_value(); }
    };
    struct ShadowCaster
    {
        size_t model;
        glm::mat4 transform;
        uint32_t variant;
        uint64_t poseRevision;
        bool operator==(const ShadowCaster&) const = default;
    };
    struct LocalShadowKey
    {
        DepthPass type;
        glm::vec4 positionFar;
        glm::mat4 spotProjection;
        bool operator==(const LocalShadowKey&) const = default;
    };
    struct ShadowUpdates
    {
        std::span<const glm::mat4> sun;
        DepthPass localType{};
        std::span<const glm::mat4> local;
    };

    void createInstance();
    void createDevice();
    uint32_t findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags properties);
    Buffer createBuffer(VkDeviceSize size, VkBufferUsageFlags usage,
                        VkMemoryPropertyFlags properties);
    Buffer uploadBuffer(const void* data, VkDeviceSize size, VkBufferUsageFlags usage,
                        const UploadCommands& upload);
    void destroyBuffer(Buffer& buffer);
    void beginUpload(VkCommandBuffer command);
    void endUpload(VkCommandBuffer command, VkFence fence = VK_NULL_HANDLE);
    Image createImage(VkExtent2D extent, VkFormat format, VkImageUsageFlags usage,
                      VkImageAspectFlags aspect, uint32_t mipLevels = 1,
                      VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT, uint32_t layers = 1,
                      bool cube = false, uint32_t depth = 1);
    void destroyImage(Image& image);
    Image createTexture(const TextureSource& source, const UploadCommands& upload);
    Image uploadImage(const void* pixels, VkExtent2D extent, VkFormat format, VkDeviceSize bytes,
                      uint32_t mipLevels, VkCommandBuffer command, VkFence fence = VK_NULL_HANDLE,
                      std::span<const size_t> mipOffsets = {}, uint32_t depth = 1);
    void createEnvironment();
    Buffer createIrradianceBuffer(const IrradianceSH& sh);
    Image precomputeEnvironment(const char* shaderFilename, VkExtent2D extent,
                                uint32_t mipLevels = 1, bool sheen = false);
    void generateMipmaps(const Image& image, VkExtent2D extent, uint32_t copiedLevels,
                         uint32_t mipLevels, VkCommandBuffer command);
    void createDescriptors();
    void writeSampledImage(VkDescriptorSet set, uint32_t binding, VkImageView view,
                           VkSampler sampler);
    void createModelDescriptors(ModelResources& model);
    void destroyModel(ModelResources& model);
    void createShadowResources();
    void updateShadowCasters(std::span<const ModelInstance> scene);
    void createPipeline(PipelineType type);
    using TopologyPipelines = std::array<VkPipeline, static_cast<size_t>(PrimitiveTopology::Count)>;
    TopologyPipelines& geometryPipelines(PipelineType type);
    void destroyPipelines(TopologyPipelines& pipelines);
    void createRenderTargets(VkExtent2D size, VkSampleCountFlagBits samples);
    void prepareFilter(ScreenFilter& filter, PipelineType type, VkImageView source,
                       VkSampler sampler);
    void prepareSsao();
    void preparePicking(const FrameDraws& draws);
    void preparePostprocess(bool bloom);
    void destroyRenderTargets();
    void createSwapchain();
    void destroySwapchain();
    void destroy();
    void* mapPoseBuffer(Buffer& buffer, VkDeviceSize& capacity, VkDeviceSize bytes,
                        uint32_t binding, bool hasData);
    void uploadPose(std::span<const RenderInstance> instances, size_t jointCount, size_t morphCount,
                    size_t materialCount);
    FrameDraws collectDraws(std::span<const RenderInstance> instances, const glm::mat4& view,
                            const glm::mat4& clip, bool collectShadowCasters) const;
    void recordGeometry(std::span<const DrawItem> draws, PipelineType type, int shadowView = -1,
                        VkPipeline opaqueDepth = VK_NULL_HANDLE);
    void recordDepth(std::span<const DrawItem> draws, DepthPass type,
                     std::span<const glm::mat4> projections = {});
    void recordPicking(const FrameDraws& draws);
    void recordPickCopy(VkOffset2D pixel);
    void recordTransmissionBackground();
    void updateColorLut();
    void createExposureMeter();
    void updateExposure(bool enabled);
    void recordExposureMeter();
    void recordFilter(const ScreenFilter& filter, glm::vec4 parameters);
    void record(uint32_t imageIndex, const FrameDraws& draws, VkRect2D viewport, bool bloom,
                bool meterExposure, glm::vec4 aoProjection, const ShadowUpdates& shadows,
                const std::function<void(VkCommandBuffer)>& overlay);

    GLFWwindow* window_;
    VkInstance instance_{};
    VkDebugUtilsMessengerEXT messenger_{};
    VkSurfaceKHR surface_{};
    VkPhysicalDevice physicalDevice_{};
    bool bcTextures_{};
    VkDevice device_{};
    uint32_t graphicsFamily_{};
    uint32_t presentFamily_{};
    VkQueue graphicsQueue_{};
    VkQueue presentQueue_{};
    std::mutex queueMutex_;
    VkSwapchainKHR swapchain_{};
    VkFormat format_{};
    VkExtent2D extent_{};
    VkExtent2D sceneExtent_{};
    VkFormat depthFormat_{};
    VkSampleCountFlagBits msaaSamples_ = VK_SAMPLE_COUNT_1_BIT;
    VkSampleCountFlagBits sceneSamples_ = VK_SAMPLE_COUNT_1_BIT;
    Image depth_;
    Image shadowMap_;
    std::array<VkImageView, RenderSettings::maxShadowCascades> shadowLayers_{};
    Image pointShadowMap_;
    Image spotShadowMap_;
    std::array<VkImageView, 6> pointShadowFaces_{};
    VkSampler shadowSampler_{};
    std::vector<ShadowCaster> shadowCasters_;
    std::vector<glm::mat4> cachedSunShadows_;
    std::array<std::vector<glm::vec4>, RenderSettings::maxShadowCascades> sunCasterPlanes_;
    std::optional<LocalShadowKey> cachedLocalShadow_;
    Image hdrColor_;
    VkPipeline meteringPipeline_{};
    Buffer exposureReadback_;
    void* exposureMapped_{};
    Exposure exposure_;
    Image colorLut_;
    WhiteBalance lutWhiteBalance_;
    bool exposurePending_ = false;
    Image transmissionBackground_;
    Image msaaColor_;
    Image objectIds_;
    Image pickingDepth_;
    Buffer pickReadback_;
    bool pickPending_ = false;
    VkExtent2D halfExtent_{};
    Image aoDepth_;
    ScreenFilter ssao_;
    ScreenFilter bloom_;
    std::vector<ModelResources> models_;
    std::mutex modelsMutex_;
    RenderSettings defaultSettings_;
    Image environment_;
    Buffer irradiance_;
    Image prefilteredEnvironment_;
    Image prefilteredSheen_;
    Image brdfLut_;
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
    Buffer sceneBuffer_;
    Buffer jointBuffer_;
    VkDeviceSize jointBufferSize_{};
    Buffer emptyGeometryBuffer_;
    Buffer morphWeightBuffer_;
    VkDeviceSize morphWeightBufferSize_{};
    Buffer materialBuffer_;
    VkDeviceSize materialBufferSize_{};
    void* sceneMapped_{};
    VkSemaphore acquired_{};
    VkFence frameFence_{};
    FrameProfiler profiler_;
    bool resized_ = false;
};
