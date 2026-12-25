#pragma once

#include "Scene/Entity.h"
#include <filesystem>
#include <vector>

class Scene;
class SceneEditing;
class Workspace;
class NotificationManager;
struct CameraView;

class ScenePanel
{
  public:
    ScenePanel(SceneEditing& editing, Workspace& workspace, NotificationManager& notifications)
        : editing_(editing), workspace_(workspace), notifications_(notifications)
    {
    }
    Entity draw(const Scene& scene, const CameraView& camera, bool readOnly);

  private:
    void drawSceneSelector();
    Entity drawHierarchy(const Scene& scene, const CameraView& camera, bool readOnly, bool create);
    SceneEditing& editing_;
    Workspace& workspace_;
    NotificationManager& notifications_;
    std::vector<std::filesystem::path> projectScenes_;
};
