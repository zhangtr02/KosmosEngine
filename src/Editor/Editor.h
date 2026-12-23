#pragma once

#include "Editor/Gizmos/TransformGizmo.h"
#include "EditorCamera.h"
#include "Runtime/Engine.h"

#include <filesystem>
#include <optional>
#include <string>

struct GLFWwindow;

class Editor
{
  public:
    Editor(GLFWwindow* window, Engine& engine);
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
    void replaceScene(SceneDocument document, std::filesystem::path path);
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
    bool createEntity(const std::string& baseName, std::optional<ModelHandle> model = {},
                      std::optional<LightComponent> light = {});
    float navigationDistance() const;
    void focusEntity(Entity entity, float aspect);
    void drawScenePanel(float aspect);
    void drawPerformancePanel();
    void drawAssetsPanel(float aspect);
    void drawDetailsPanel(bool& editingLightAngle);
    void drawModelProperties(ModelComponent& model);
    void drawAnimationControls(Animator& animator);
    void drawRenderingSettings();

    GLFWwindow* window_;
    Engine& engine_;
    Renderer& renderer_;
    AssetManager& assets_;
    AssetLoader& assetLoader_;
    Scene& scene_;
    EditorCamera camera_;
    TransformGizmo gizmo_;
    OverlayTarget overlay_{};
    std::filesystem::path openingScene_;
    std::string importName_;
    const char* importResult_ = nullptr;
    double importNoticeUntil_ = 0.0;
    std::filesystem::path scenePath_;
    FileAction pendingAction_ = FileAction::None;
    bool dirty_ = false;
    bool focusScene_ = false;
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
