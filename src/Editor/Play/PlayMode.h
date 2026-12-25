#pragma once

#include "Editor/Notifications/NotificationManager.h"
#include "Platform/GlfwInput.h"
#include "Platform/Process.h"
#include "Runtime/Engine.h"

class EditorViewport;
class PhysicsDebug;
class Workspace;

class PlayMode
{
  public:
    PlayMode(Engine& engine, GlfwInput& input, NotificationManager& notifications,
             PhysicsDebug& debug)
        : engine_(engine), input_(input), notifications_(notifications), physicsDebug_(debug)
    {
    }
    void prepare();
    void cancelPending() { setPendingPlay(false); }
    void drawToolbar(Workspace& workspace, EditorViewport& viewport, bool sceneLoaded,
                     bool closing);
    void drawDetails(const PlaySession& play, Entity selected);
    void update(PlaySession& play, float deltaTime, const Input& input,
                std::optional<glm::vec2> cursorUV, float aspect, bool advance);

  private:
    enum class Target
    {
        InEditor,
        Standalone
    };
    void launchStandalone(const Workspace& workspace);
    void setPendingPlay(bool pending);
    void updateColliderNotification();
    void drawPlayModeMenu(bool enabled);
    void drawStandaloneLaunch(bool requested, Workspace& workspace,
                              const EditorCameraState& camera);
    bool routePlayInput(const PlaySession& play, const Input& input,
                        std::optional<glm::vec2> cursorUV, float aspect);
    Engine& engine_;
    GlfwInput& input_;
    NotificationManager& notifications_;
    PhysicsDebug& physicsDebug_;
    Target target_ = Target::InEditor;
    Process playerProcess_;
    NotificationId colliderNotice_ = 0;
    PhysicsPreparation physicsPreparation_;
    bool pendingPlay_ = false;
};
