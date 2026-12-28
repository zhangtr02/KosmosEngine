#pragma once

#include "Assets/ImportProgress.h"
#include "Core/SceneTimings.h"
#include "RenderOptions.h"
#include "RendererSettings.h"
#include <memory>

class Window;
class JobSystem;
class TextureLoader;
struct ModelId;
struct CameraView;
struct FrameProfile;
struct RenderScene;
struct SceneRenderSettings;
struct ImportedModel;
struct VulkanOverlay;

class Renderer
{
  public:
    static constexpr uint32_t defaultFramesInFlight = 2;
    Renderer(Window& window, JobSystem& jobs, uint32_t framesInFlight = defaultFramesInFlight);
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    RendererSettings settings;
    bool supportsMsaa(uint32_t samples) const;
    bool supportsGpuDriven() const;
    const FrameProfile& lastFrame() const;
    const SceneRenderSettings& sceneDefaults() const;
    void resetSceneHistory();
    VulkanOverlay& overlay();
    void uploadModel(ModelId id, ImportedModel& model, TextureLoader& textures,
                     const ImportProgress& progress = {});
    bool releaseModel(ModelId id);
    void draw(const RenderScene& input, const SceneRenderSettings& rendering,
              const CameraView& camera, const RenderOptions& options, SceneTimings timings = {});
    std::optional<uint32_t> takePickResult();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
