#pragma once

#include "Editor/Gizmos/TransformGizmo.h"
#include "Editor/Notifications/NotificationManager.h"
#include "Editor/PhysicsDebug.h"
#include "Editor/PlayerProcess.h"
#include "Input/GlfwInput.h"
#include "Runtime/Engine.h"
#include "Runtime/Camera/FreeFlightController.h"
#include "Runtime/Camera/ViewportCamera.h"

#include <filesystem>
#include <functional>
#include <future>
#include <optional>
#include <string>
#include <vector>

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
    enum class PlayMode
    {
        InEditor,
        Standalone
    };
    enum class FileAction
    {
        None,
        NewProject,
        OpenProject,
        CookContent,
        CloseProject,
        New,
        Open,
        Save,
        SaveAs,
        Close,
        Import
    };

    struct FileRequest
    {
        FileAction action = FileAction::None;
        std::filesystem::path path;
    };

    std::filesystem::path chooseFile(FileAction action);
    bool drawMenuBar();
    bool processFileRequest();
    void drawPlayModeMenu(bool enabled);
    void drawStandaloneLaunch(bool requested);
    void drawPlayControls();
    void drawPlayDetails(const PlaySession& play);
    bool saveScene(bool saveAs);
    void setMainScene();
    void replaceScene(SceneDocument document, std::filesystem::path path, Project project);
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
    void chooseImportFile(FileAction action);
    void beginCook();
    void pollCook();
    void beginImport(FileAction action, const std::filesystem::path& source);
    void pollImport();
    void finishImport(NotificationType type, const char* title, const char* error = "");
    void setPendingPlay(bool pending);
    void updateColliderNotification();
    bool createEntity(const std::string& baseName, const std::function<void(Entity)>& setup = {});
    void createCamera();
    void createPlayer();
    void createLight(LightComponent light);
    float navigationDistance(glm::vec3 position) const;
    void focusEntity(Entity entity, float aspect);
    void drawSceneSelector();
    void drawScenePanel(float aspect);
    void drawHierarchy(float aspect, bool create);
    void drawStatsPanel();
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
    ViewportCamera camera_;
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
    NotificationManager notifications_;
    std::future<void> cookJob_;
    NotificationId cookNotice_ = 0;
    NotificationId importNotice_ = 0;
    NotificationId colliderNotice_ = 0;
    std::filesystem::path scenePath_;
    FileRequest pendingFile_;
    std::vector<std::filesystem::path> projectScenes_;
    PlayMode playMode_ = PlayMode::InEditor;
    PlayerProcess playerProcess_;
    PhysicsDebug physicsDebug_;
    bool dirty_ = false;
    bool focusScene_ = false;
    bool sceneJustLoaded_ = false;
    PhysicsPreparation physicsPreparation_;
    bool pendingPlay_ = false;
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
};
