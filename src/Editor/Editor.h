#pragma once

#include "EditorCamera.h"
#include "Renderer.h"
#include "Scene/Scene.h"
#include "TransformGizmo.h"

#include <atomic>
#include <future>
#include <optional>
#include <string>
#include <vector>

struct GLFWwindow;

class Editor
{
  public:
    Editor(GLFWwindow* window, Renderer& renderer);
    ~Editor();
    Editor(const Editor&) = delete;
    Editor& operator=(const Editor&) = delete;
    void frame(float deltaTime);

  private:
    struct Asset
    {
        std::string name;
        ModelHandle model;
        std::optional<XmpMetadata> xmp;
        uint32_t instancesCreated = 0;
    };

    std::optional<VkOffset2D> updatePicking(bool gizmoInput, VkRect2D viewport);
    void renderScene(VkRect2D viewport, std::optional<VkOffset2D> pickPixel);
    void syncOverlay();
    void destroyOverlay();
    float updateStyle();
    void importAsset();
    void pollImport();
    void showImportResult(const char* result);
    void drawImportNotification(float right, float bottom, float scale);
    bool addObject(size_t asset);
    float navigationDistance() const;
    void frameObject(Entity entity, float aspect);
    void drawScene(float aspect);
    void drawPerformance();
    void drawAssets(float aspect);
    void drawDetails();
    void drawAnimation(SceneObject& object);
    void drawRenderingSettings();

    GLFWwindow* window_;
    Renderer& renderer_;
    EditorCamera camera_;
    TransformGizmo gizmo_;
    OverlayTarget overlay_{};
    std::atomic<ImportStage> importStage_{ImportStage::Reading};
    std::atomic<bool> stopImport_{false};
    std::future<Asset> importJob_;
    std::string importName_;
    const char* importResult_ = nullptr;
    double importNoticeUntil_ = 0.0;
    std::vector<Asset> assets_;
    Scene scene_;
    std::optional<size_t> selectedAsset_;
    Entity selected_;
    size_t metadataAsset_ = 0;
    std::optional<glm::vec2> pickPress_;
    std::optional<int> pendingTemperature_;
    FrameProfile profile_;
    double nextProfileUpdate_ = 0.0;
    float appliedScale_ = 0.0f;
    char filter_[64]{};
    std::string error_;
};
