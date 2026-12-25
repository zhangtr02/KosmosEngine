#pragma once

#include "Assets/Model/ModelHandle.h"
#include "Notifications/NotificationManager.h"
#include "Scene/EditorCameraState.h"
#include <filesystem>
#include <future>
#include <optional>

class Engine;
class SceneEditing;
class Project;
struct SceneDocument;
struct GLFWwindow;

enum class FileAction
{
    None,
    NewProject,
    OpenProject,
    CookContent,
    CloseProject,
    NewScene,
    OpenScene,
    SaveScene,
    SaveSceneAs,
    Exit,
    ImportModel
};

// A request stays pending while the unsaved-changes dialog is open.
class Workspace
{
  public:
    struct Changes
    {
        std::optional<EditorCameraState> loadedCamera;
        ModelId importedAsset;
        bool projectChanged = false;
        bool saved = false;
    };
    Workspace(GLFWwindow* window, Engine& engine, SceneEditing& editing,
              NotificationManager& notifications);
    ~Workspace();
    const Project& project() const;
    const auto& scenePath() const { return scenePath_; }
    bool opening() const { return !openingScene_.empty(); }
    bool loading() const;
    bool cooking() const { return cookJob_.valid(); }
    bool modified() const;
    void request(FileAction action, std::filesystem::path path = {});
    FileAction pending() const { return pendingFile_.action; }
    void cancelRequest() { pendingFile_ = {}; }
    bool executeRequest(const EditorCameraState& camera);
    bool saveScene(const EditorCameraState& camera, bool saveAs = false);
    void setMainScene();
    bool needsConfirmation() const;
    void cancelImport();
    void update();
    Changes takeChanges();

  private:
    struct FileRequest
    {
        FileAction action = FileAction::None;
        std::filesystem::path path;
    };
    void replaceScene(SceneDocument document, std::filesystem::path path, Project project);
    void chooseImportFile(FileAction action);
    void beginImport(FileAction action, const std::filesystem::path& source);
    void pollImport();
    void finishImport(NotificationType type, const char* title, const char* error = "");
    void beginCook();
    void pollCook();

    GLFWwindow* window_;
    Engine& engine_;
    SceneEditing& editing_;
    NotificationManager& notifications_;
    std::filesystem::path scenePath_, openingScene_;
    FileRequest pendingFile_;
    Changes changes_;
    std::future<void> cookJob_;
    NotificationId cookNotice_ = 0;
    NotificationId importNotice_ = 0;
};
