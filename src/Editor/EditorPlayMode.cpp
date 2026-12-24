#include "Editor.h"
#include "Editor/EditorWidgets.h"
#include "Editor/Icons.h"

#include <GLFW/glfw3.h>
#include <algorithm>
#include <exception>
#include <imgui.h>

// Canceling a play request leaves the shared mesh cook running.
void Editor::setPendingPlay(bool pending)
{
    if (pendingPlay_ == pending)
        return;
    pendingPlay_ = pending;
    updateColliderNotification();
}

void Editor::updateColliderNotification()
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

void Editor::drawPlayModeMenu(bool enabled)
{
    constexpr auto popup = "##PlayMode";
    if (EditorWidgets::iconButton(Icons::Dropdown, "Play Mode",
                                  {.enabled = enabled, .selected = ImGui::IsPopupOpen(popup)}))
        ImGui::OpenPopup(popup);

    auto anchor = ImGui::GetItemRectMax();
    anchor.x -= 0.5f * ImGui::GetItemRectSize().x;
    ImGui::SetNextWindowPos(anchor, ImGuiCond_Appearing, {0.5f, 0});
    ImGui::SetNextWindowBgAlpha(1.0f);
    if (ImGui::BeginPopup(popup))
    {
        if (ImGui::MenuItem("Play in Editor", nullptr, playMode_ == PlayMode::InEditor))
            playMode_ = PlayMode::InEditor;
        if (ImGui::MenuItem("Standalone Game", nullptr, playMode_ == PlayMode::Standalone))
            playMode_ = PlayMode::Standalone;
        ImGui::EndPopup();
    }
}

void Editor::drawStandaloneLaunch(bool requested)
{
    constexpr auto prompt = "Save before playing?";
    if (requested && dirty_ && !scenePath_.empty())
    {
        ImGui::OpenPopup(prompt);
        requested = false;
    }
    if (ImGui::BeginPopupModal(prompt, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextUnformatted("Standalone Game loads the saved scene.");
        requested = ImGui::Button("Save and Play");
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape) || requested)
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (!requested)
        return;
    if ((scenePath_.empty() || dirty_) && !saveScene(false))
        return;
    playerProcess_.launch(scenePath_, engine_.project().file());
}

void Editor::drawPlayControls()
{
    if (const auto code = playerProcess_.pollExitCode(); code && *code != 0)
        notifications_.show(NotificationType::Error, "Standalone Game failed",
                            "KosmosPlayer exited with code " + std::to_string(*code));

    auto* play = engine_.playSession();
    const bool paused = play && play->paused();
    const bool standalone = playMode_ == PlayMode::Standalone;
    const bool failed = physicsPreparation_.state == PhysicsPreparation::Failed;
    const bool canChoose = !play && !assetLoader_.isLoading() && !pendingPlay_;
    const bool busy = standalone ? playerProcess_.running() : failed;
    const bool ready = canChoose && pendingFile_.action == FileAction::None && !busy &&
                       !sceneJustLoaded_ && !focusScene_ && !gizmo_.dragging() && !navigating() &&
                       !ImGui::GetIO().WantTextInput;

    // Keep the controls in the same place across mode changes.
    const auto& style = ImGui::GetStyle();
    const float width = EditorWidgets::iconButtonWidth();
    const float right = ImGui::GetWindowWidth() - style.WindowPadding.x;
    ImGui::SetCursorPosX(
        std::max(ImGui::GetCursorPosX(), right - 5 * width - 3 * style.ItemSpacing.x));
    using EditorWidgets::iconButton;
    const char* tooltip = pendingPlay_               ? "Preparing physics"
                          : !standalone && failed    ? physicsPreparation_.error.c_str()
                          : !standalone              ? "Play in Editor (F5)"
                          : playerProcess_.running() ? "Standalone game running"
                                                     : "Standalone Game (F5)";
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, style.ItemSpacing.y});
    const bool clicked = iconButton(standalone ? Icons::Standalone : Icons::Play, tooltip,
                                    {.enabled = ready, .tint = IM_COL32(83, 207, 123, 255)});
    ImGui::PopStyleVar();
    drawPlayModeMenu(canChoose);
    const bool pause = iconButton(Icons::Pause, paused ? "Resume (P)" : "Pause (P)",
                                  {.enabled = play != nullptr, .selected = paused});
    const bool step = iconButton(Icons::Step, "Step", {.enabled = paused});
    const bool stop =
        iconButton(Icons::Stop, pendingPlay_ ? "Cancel Play (Esc)" : "Stop (Esc)",
                   {.enabled = play || pendingPlay_, .tint = IM_COL32(234, 92, 92, 255)});

    const bool shortcut = ImGui::Shortcut(ImGuiKey_F5, ImGuiInputFlags_RouteGlobal);
    const bool start =
        ready && (clicked || shortcut) && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup);
    if (start)
        pickPress_.reset();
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
        else if (standalone)
            drawStandaloneLaunch(start);
        else if (pendingPlay_)
        {
            if (stop || ImGui::IsKeyPressed(ImGuiKey_Escape, false) ||
                glfwWindowShouldClose(window_) || pendingFile_.action != FileAction::None ||
                assetLoader_.isLoading())
                setPendingPlay(false);
            // Let a click on the notification's Cancel button finish before starting.
            else if (physicsPreparation_.state == PhysicsPreparation::Ready &&
                     !ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
                     !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) &&
                     !ImGui::IsAnyItemActive() && !gizmo_.dragging() && !navigating())
            {
                setPendingPlay(false);
                engine_.startPlay(activeView());
            }
        }
        else if (start && physicsPreparation_.state == PhysicsPreparation::Building)
            setPendingPlay(true);
        else if (start)
            engine_.startPlay(activeView());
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
