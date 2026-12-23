#include "Editor.h"
#include "Editor/EditorWidgets.h"
#include "Editor/Icons.h"
#include "Scene/Systems/CameraSystem.h"

#include <algorithm>
#include <exception>
#include <imgui.h>

void Editor::drawPlayControls()
{
    auto* play = engine_.playSession();
    const bool paused = play && play->paused();
    const bool ready = !play && !buildingColliders_ && !assetLoader_.isLoading() &&
                       !sceneJustLoaded_ && !focusScene_ && !gizmo_.dragging() && !navigating() &&
                       !ImGui::GetIO().WantTextInput &&
                       !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup);

    // Keep all four targets in the same place across mode changes.
    const auto& style = ImGui::GetStyle();
    const float width = EditorWidgets::iconButtonWidth();
    const float right = ImGui::GetWindowWidth() - style.WindowPadding.x;
    ImGui::SetCursorPosX(
        std::max(ImGui::GetCursorPosX(), right - 4 * width - 3 * style.ItemSpacing.x));
    using EditorWidgets::iconButton;
    const bool start = iconButton(Icons::Play, "Play (F5)",
                                  {.enabled = ready, .tint = IM_COL32(83, 207, 123, 255)});
    const bool pause = iconButton(Icons::Pause, paused ? "Resume (P)" : "Pause (P)",
                                  {.enabled = play != nullptr, .selected = paused});
    const bool step = iconButton(Icons::Step, "Step", {.enabled = paused});
    const bool stop = iconButton(Icons::Stop, "Stop (Esc)",
                                 {.enabled = play != nullptr, .tint = IM_COL32(234, 92, 92, 255)});

    try
    {
        if (play)
        {
            if (stop || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
                engine_.stopPlay();
            else if (pause || ImGui::IsKeyPressed(ImGuiKey_P, false))
                play->setPaused(!paused);
            else if (step)
                play->step();
        }
        else if (ready && (start || ImGui::Shortcut(ImGuiKey_F5, ImGuiInputFlags_RouteGlobal)))
        {
            engine_.startPlay(activeView());
            pickPress_.reset();
        }
    }
    catch (const std::exception& error)
    {
        engine_.stopPlay();
        notifications_.show(NotificationType::Error, "Play Mode failed", error.what());
    }
}

bool Editor::routePlayInput(const PlaySession& play, const Input& input,
                            std::optional<glm::vec2> cursorUV, float aspect)
{
    const auto& scene = play.scene();
    const auto camera = scene.mainCamera();
    const bool capture = CharacterSystem::controlledCharacter(scene) ||
                         scene.tryGet<CameraControllerComponent>(camera);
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
            const auto view = CameraSystem::getView(scene, camera);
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

void Editor::drawPlayDetails(const PlaySession& play)
{
    const auto& scene = play.scene();
    ImGui::SeparatorText(play.paused() ? "Paused" : "Playing");
    ImGui::Text("Time  %.3f s", double(play.ticks()) * PlaySession::fixedDeltaTime);
    ImGui::Text("Tick  %llu", static_cast<unsigned long long>(play.ticks()));
    ImGui::SeparatorText("Main Camera");
    if (const auto camera = scene.mainCamera())
    {
        ImGui::TextWrapped("%s", scene.entities().name(camera).c_str());
        if (!play.paused() && CharacterSystem::controlledCharacter(scene))
            ImGui::TextWrapped(
                "%s", input_.captured()
                          ? "WASD to move. Space to jump. Tab releases the mouse. P pauses."
                          : "Click the viewport to walk.");
        else if (!play.paused() && scene.tryGet<CameraControllerComponent>(camera))
            ImGui::TextWrapped(
                "%s", input_.captured()
                          ? "WASD / QE to move. Shift to boost. Tab releases the mouse. P pauses."
                          : "Click the viewport to fly.");
    }

    if (physicsDebug_.enabled)
    {
        if (const auto* state =
                play.characters().state(CharacterSystem::controlledCharacter(scene)))
        {
            ImGui::SeparatorText("Character");
            ImGui::TextUnformatted(state->grounded ? "Grounded" : "Airborne");
            if (state->onWall)
                ImGui::TextUnformatted("Wall contact");
            if (state->onCeiling)
                ImGui::TextUnformatted("Ceiling contact");
        }
        // A first-person camera can be fully inside the trigger's wireframe.
        bool showHeader = true;
        for (const auto& [entity, collider] : scene.components<ColliderComponent>())
        {
            if (!collider.enabled || !collider.isTrigger || !play.physics().isTriggerActive(entity))
                continue;
            if (showHeader)
                ImGui::SeparatorText("Active Triggers");
            showHeader = false;
            ImGui::TextUnformatted(scene.entities().name(entity).c_str());
        }
    }

    if (const auto* model = scene.tryGet<ModelComponent>(selected_); model && model->animator())
    {
        const auto& animator = *model->animator();
        const auto& clip = animator.clips()[animator.clipIndex()];
        ImGui::SeparatorText("Animation");
        ImGui::TextWrapped("%s", scene.entities().name(selected_).c_str());
        ImGui::TextWrapped("%s", clip.name.c_str());
        ImGui::Text("%.3f / %.3f s", animator.time(), clip.duration);
    }
}
