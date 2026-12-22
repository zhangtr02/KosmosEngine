#pragma once

#include "EditorCamera.h"
#include "Renderer.h"
#include "Runtime/AssetManager.h"
#include "Scene/SceneSerializer.h"
#include "TransformGizmo.h"

#include <atomic>
#include <filesystem>
#include <future>
#include <optional>
#include <string>

struct GLFWwindow;

class Editor
{
  public:
    Editor(GLFWwindow* window, Renderer& renderer);
    ~Editor();
    Editor(const Editor&) = delete;
    Editor& operator=(const Editor&) = delete;
    bool frame(float deltaTime);

  private:
    enum class FileAction
    {
        None,
        New,
        Open,
        Save,
        SaveAs,
        Close,
        Import
    };
    std::filesystem::path chooseFile(FileAction action);
    bool drawFileMenu();
    bool saveScene(bool saveAs);
    void replaceScene(SceneState state, std::filesystem::path path);
    void updateTitle();

    std::optional<VkOffset2D> updatePicking(bool gizmoInput, VkRect2D viewport);
    Entity drawLightGizmos(const EditorViewport& view, bool acceptsInput, bool editingAngle) const;
    void renderScene(VkRect2D viewport, std::optional<VkOffset2D> pickPixel);
    void syncOverlay();
    void destroyOverlay();
    float updateStyle();
    void startImport(FileAction action);
    void pollImport();
    void showImportResult(const char* result);
    void drawImportNotification(float right, float bottom, float scale);
    bool addObject(const std::string& baseName, std::optional<ModelHandle> model = {},
                   std::optional<LightComponent> light = {});
    float navigationDistance() const;
    void frameObject(Entity entity, float aspect);
    void drawScene(float aspect);
    void drawPerformance();
    void drawAssets(float aspect);
    void drawDetails(bool& editingLightAngle);
    void drawModel(ModelComponent& model);
    void drawAnimation(ModelComponent& model);
    void drawRenderingSettings();

    GLFWwindow* window_;
    Renderer& renderer_;
    AssetManager assets_;
    EditorCamera camera_;
    TransformGizmo gizmo_;
    OverlayTarget overlay_{};
    std::atomic<ImportStage> importStage_{ImportStage::Reading};
    std::atomic<bool> stopImport_{false};
    std::future<std::optional<SceneState>> importJob_;
    std::filesystem::path openingScene_;
    std::string importName_;
    const char* importResult_ = nullptr;
    double importNoticeUntil_ = 0.0;
    Scene scene_;
    std::filesystem::path scenePath_;
    FileAction pendingAction_ = FileAction::None;
    bool dirty_ = false;
    bool frameScene_ = false;
    bool sceneJustLoaded_ = false;
    ModelId selectedAsset_;
    Entity selected_;
    ModelId metadataAsset_;
    std::optional<glm::vec2> pickPress_;
    std::optional<int> pendingTemperature_;
    FrameProfile profile_;
    double nextProfileUpdate_ = 0.0;
    float appliedScale_ = 0.0f;
    char filter_[64]{};
    std::string error_;
};
