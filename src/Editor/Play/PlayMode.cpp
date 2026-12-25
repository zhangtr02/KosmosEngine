#include "PlayMode.h"
#include "Core/SystemPaths.h"
#include "Editor/Viewport/PhysicsDebug.h"
#include "Editor/Workspace.h"
#include <imgui.h>

void PlayMode::launchStandalone(const Workspace& workspace)
{
    const auto player = executableDirectory() / "KosmosPlayer.exe";
    if (!std::filesystem::is_regular_file(player))
        throw std::runtime_error("KosmosPlayer.exe is missing from the editor directory.");
    if (!std::filesystem::is_regular_file(workspace.scenePath()))
        throw std::runtime_error("Scene file missing. Save the scene and try again.");
    std::vector<std::filesystem::path> args;
    if (workspace.project())
        args = {workspace.project().file(), "--scene"};
    args.push_back(std::filesystem::absolute(workspace.scenePath()));
    playerProcess_.launch(player, args);
}

void PlayMode::prepare()
{
    const auto physics = engine_.preparePhysics();
    if (physics != physicsPreparation_)
    {
        physicsPreparation_ = physics;
        if (physics.state == PhysicsPreparation::Failed)
            pendingPlay_ = false;
        if (!pendingPlay_)
            updateColliderNotification();
    }
}

// Canceling a play request leaves the shared mesh cook running.
void PlayMode::setPendingPlay(bool pending)
{
    if (pendingPlay_ == pending)
        return;
    pendingPlay_ = pending;
    updateColliderNotification();
}

void PlayMode::updateColliderNotification()
{
    if (colliderNotice_)
        notifications_.dismiss(colliderNotice_);
    colliderNotice_ = 0;
    if (physicsPreparation_.state == PhysicsPreparation::Failed)
        colliderNotice_ = notifications_.show(NotificationType::Error, "Mesh collider failed",
                                              physicsPreparation_.error);
    else if (pendingPlay_)
        colliderNotice_ =
            notifications_.progress("Preparing physics", "Play will start when ready.",
                                    [this]
                                    {
                                        setPendingPlay(false);
                                    });
    else if (physicsPreparation_.state == PhysicsPreparation::Building)
        colliderNotice_ = notifications_.progress("Building mesh colliders");
}

bool PlayMode::routePlayInput(const PlaySession& play, const Input& input,
                              std::optional<glm::vec2> cursorUV, float aspect)
{
    const auto camera = play.scene().mainCamera();
    const bool capture = play.needsMouseCapture();
    if (play.paused() || !camera || !input_.focused() || ImGui::GetIO().WantCaptureKeyboard ||
        ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) || input.isPressed(Key::Tab) ||
        (input_.captured() && !capture))
    {
        physicsDebug_.cancel();
        if (input_.captured())
        {
            input_.capture(false);
            input_.reset();
        }
        return false;
    }

    if (input_.captured())
        cursorUV = glm::vec2(0.5f);
    if (cursorUV && input.isPressed(MouseButton::Left))
    {
        const bool ctrl = input.isDown(Key::LeftControl) || input.isDown(Key::RightControl);
        if (physicsDebug_.enabled && ctrl)
        {
            const auto view = play.renderCamera();
            const float tanHalfFov =
                glm::tan(glm::radians(view.settings.verticalFovDegrees * 0.5f));
            physicsDebug_.queuePush(Ray::fromViewport(view.view, *cursorUV, aspect, tanHalfFov));
            return input_.captured();
        }
        if (capture && !input_.captured() && !ctrl)
        {
            input_.capture(true);
            input_.reset();
            return false;
        }
    }
    return input_.captured() || (!capture && cursorUV.has_value());
}

void PlayMode::update(PlaySession& play, float deltaTime, const Input& input,
                      std::optional<glm::vec2> cursorUV, float aspect, bool advance)
{
    if (advance)
    {
        try
        {
            const bool gameInput = routePlayInput(play, input, cursorUV, aspect);
            engine_.update(deltaTime, gameInput ? &input : nullptr,
                           [this](PhysicsSystem& physics)
                           {
                               physicsDebug_.applyPending(
                                   physics,
                                   CharacterSystem::controlledCharacter(engine_.activeScene()));
                           });
        }
        catch (const std::exception& error)
        {
            notifications_.show(NotificationType::Error, "Play Mode stopped", error.what());
            engine_.stopPlay();
            return;
        }
    }
    if (!play.scene().mainCamera())
    {
        notifications_.show(NotificationType::Warning, "Play Mode stopped", "No active camera.");
        engine_.stopPlay();
    }
}
