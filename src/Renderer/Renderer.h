#pragma once

#include "Assets/ImportProgress.h"
#include "Lighting/LightClusters.h"
#include "RenderPipeline.h"

struct GLFWwindow;
class JobSystem;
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
    Renderer(GLFWwindow* window, JobSystem& jobs);
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    RendererSettings settings;
    bool supportsMsaa(uint32_t samples) const { return pipeline_.supportsMsaa(samples); }
    bool supportsGpuDriven() const { return context_.supportsGpuDriven(); }
    const FrameProfile& lastFrame() const { return frame_.profiler.lastFrame(); }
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
              std::optional<VkOffset2D> pickPixel = {}, SceneTimings timings = {});
    // Viewport-local pixel in, stable object ID out. Zero is background.
    std::optional<uint32_t> takePickResult() { return pipeline_.takePickResult(); }

  private:
    void createSwapchain();
    void destroy();
    bool beginFrame(SceneTimings timings);
    std::vector<PreparedInstance> prepareInstances(std::span<const ModelInstance> instances);
    void prepareFrame(PreparedFrame& prepared, const RenderScene& input,
                      const SceneRenderSettings& rendering, const CameraView& cameraView,
                      VkExtent2D extent, std::optional<VkOffset2D> pickPixel);

    GLFWwindow* window_;
    JobSystem& jobs_;
    VulkanContext context_;
    VulkanSwapchain swapchain_{context_};
    FrameContext frame_{context_};
    FrameHistory history_{context_};
    Environment environment_{context_};
    RenderPipeline pipeline_{context_, frame_, history_, environment_, swapchain_, settings, jobs_};
    ShadowCache shadowCache_;
    LightClusters clusters_;
    GpuTextureCache textures_{context_};
    GpuGeometryCache geometry_{context_};
    GpuModelCache models_{context_, textures_, geometry_};
    SceneRenderSettings sceneDefaults_;

    uint32_t cameraHistoryId_ = 0;
    int framebufferWidth_ = 0, framebufferHeight_ = 0;
    bool resized_ = false;
};
