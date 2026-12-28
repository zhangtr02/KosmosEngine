#pragma once

#include "Assets/ImportProgress.h"
#include "Core/SceneTimings.h"
#include "RenderOptions.h"
#include "RendererSettings.h"
#include <memory>
#include <string>
#include <vector>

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

struct RendererConfig
{
    uint32_t framesInFlight = 2;
    bool vsync = true;
};

struct RenderDeviceInfo
{
    std::string name;
    uint32_t driverVersion;
    uint32_t width, height;
    uint32_t framesInFlight;
    bool vsync;
};

class Renderer
{
  public:
    Renderer(Window& window, JobSystem& jobs, RendererConfig config = {});
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    RendererSettings settings;
    bool supportsMsaa(uint32_t samples) const;
    bool supportsGpuDriven() const;
    RenderDeviceInfo deviceInfo() const;
    uint64_t submissionCount() const;
    const FrameProfile& lastFrame() const;
    // Wait for outstanding submissions without recording another frame.
    std::vector<FrameProfile> collectPendingProfiles();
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
