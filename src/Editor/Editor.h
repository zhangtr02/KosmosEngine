#pragma once

#include "Editor/Gizmos/TransformGizmo.h"
#include "Editor/PhysicsDebug.h"
#include "EditorCamera.h"
#include "Input/GlfwInput.h"
#include "Runtime/Engine.h"
#include "Runtime/FreeFlightController.h"

#include <filesystem>
#include <functional>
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
    bool drawMenuBar();
    void drawPlayControls();
    void drawPlayDetails(const PlaySession& play);
    bool saveScene(bool saveAs);
    void replaceScene(SceneDocument document, std::filesystem::path path);
    void updateTitle();

    std::optional<VkOffset2D> updatePicking(bool gizmoInput, VkRect2D viewport);
    CameraView activeView() const;
    void previewCamera(Entity entity);
    void drawViewportTools(const EditorViewport& view);
    void drawCameraPreview(const EditorViewport& view);
    void updateNavigation(const Input& input, float deltaTime, float viewportHeight, bool hovered);
    void stopNavigation();
    bool navigating() const { return navigation_ != Navigation::Idle; }
    bool routePlayInput(const PlaySession& play, const Input& input,
                        std::optional<glm::vec2> cursorUV, float aspect);
    void drawPhysicsDebug(const PlaySession* play, EditorViewport view) const;
    bool canScaleSelection() const;
    void drawColliderGizmo(const EditorViewport& view) const;
    Entity drawCameraGizmos(const EditorViewport& view, bool acceptsInput) const;
    Entity drawLightGizmos(const EditorViewport& view, bool acceptsInput, bool editingAngle) const;
    void renderScene(VkRect2D viewport, std::optional<VkOffset2D> pickPixel);
    void syncOverlay();
    void destroyOverlay();
    float updateStyle();
    void startImport(FileAction action);
    void pollImport();
    void showImportResult(const char* result);
    void drawNotifications(float right, float bottom, float scale);
    bool createEntity(const std::string& baseName, const std::function<void(Entity)>& setup = {});
    void createCamera();
    void createPlayer();
    void createLight(LightComponent light);
    float navigationDistance(glm::vec3 position) const;
    void focusEntity(Entity entity, float aspect);
    void drawScenePanel(float aspect);
    void drawPerformancePanel();
    void drawAssetsPanel(float aspect);
    void drawInspector(bool& editingLightAngle);
    void drawDetailsPanel(bool& editingLightAngle);
    void drawPhysicsProperties();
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
    enum class Navigation
    {
        Idle,
        Look,
        Pan
    };
    GlfwInput input_;
    Navigation navigation_ = Navigation::Idle;
    float speedStep_ = 0.0f;
    FreeFlightController flight_;
    Entity previewCamera_;
    TransformGizmo gizmo_;
    OverlayTarget overlay_{};
    std::filesystem::path openingScene_;
    std::string importName_;
    const char* importResult_ = nullptr;
    double importNoticeUntil_ = 0.0;
    std::filesystem::path scenePath_;
    FileAction pendingAction_ = FileAction::None;
    PhysicsDebug physicsDebug_;
    bool dirty_ = false;
    bool focusScene_ = false;
    bool sceneJustLoaded_ = false;
    bool buildingColliders_ = false;
    ModelId selectedAsset_;
    Entity selected_;
    Entity inspected_;
    ModelId metadataAsset_;
    std::optional<glm::vec2> pickPress_;
    std::optional<int> pendingTemperature_;
    FrameProfile profile_;
    double nextProfileUpdate_ = 0.0;
    float appliedScale_ = 0.0f;
    char filter_[64]{};
    std::string error_;
};
