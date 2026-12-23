#include "Editor.h"
#include "Scene/Systems/CameraSystem.h"

#include <algorithm>
#include <exception>
#include <imgui.h>

namespace
{
enum class Icon
{
    Play,
    Pause,
    Step,
    Stop
};

// Draw at the current DPI without requiring an icon font.
bool toolbarButton(Icon icon, const char* id, const char* tooltip, bool enabled, float width)
{
    ImGui::BeginDisabled(!enabled);
    const bool clicked = ImGui::Button(id, {width, 0});
    const auto origin = ImGui::GetItemRectMin();
    const float x = origin.x + width * 0.5f;
    const float y = origin.y + ImGui::GetFrameHeight() * 0.5f;
    const float r = ImGui::GetFontSize() * 0.32f;
    auto* draw = ImGui::GetWindowDrawList();
    ImU32 color = ImGui::GetColorU32(enabled ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    if (enabled && icon == Icon::Play)
        color = IM_COL32(55, 195, 93, 255);
    if (enabled && icon == Icon::Stop)
        color = IM_COL32(235, 61, 53, 255);
    switch (icon)
    {
    case Icon::Play:
        draw->AddTriangleFilled({x - r * 0.7f, y - r}, {x + r, y}, {x - r * 0.7f, y + r}, color);
        break;
    case Icon::Pause:
        draw->AddRectFilled({x - r * 0.8f, y - r}, {x - r * 0.25f, y + r}, color);
        draw->AddRectFilled({x + r * 0.25f, y - r}, {x + r * 0.8f, y + r}, color);
        break;
    case Icon::Step:
        draw->AddTriangleFilled({x - r, y - r}, {x + r * 0.35f, y}, {x - r, y + r}, color);
        draw->AddRectFilled({x + r * 0.55f, y - r}, {x + r, y + r}, color);
        break;
    case Icon::Stop:
        draw->AddRectFilled({x - r, y - r}, {x + r, y + r}, color, r * 0.2f);
        break;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_ForTooltip))
        ImGui::SetTooltip("%s", tooltip);
    ImGui::EndDisabled();
    return clicked;
}
} // namespace

void Editor::drawPlayControls()
{
    auto* play = engine_.playSession();
    const bool paused = play && play->paused();
    const bool ready = !play && !assetLoader_.isLoading() && !sceneJustLoaded_ && !focusScene_ &&
                       !gizmo_.dragging() && !navigating() && !ImGui::GetIO().WantTextInput &&
                       !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup);

    // Keep all four targets in the same place across mode changes.
    const auto& style = ImGui::GetStyle();
    const float width = ImGui::GetFrameHeight() * 1.2f;
    const float right = ImGui::GetWindowWidth() - style.WindowPadding.x;
    ImGui::SetCursorPosX(
        std::max(ImGui::GetCursorPosX(), right - 4 * width - 3 * style.ItemSpacing.x));
    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(0, 0, 0, 0));
    const bool start = toolbarButton(Icon::Play, "##Play", "Play (F5)", ready, width);
    if (paused)
        ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(16, 49, 93, 255));
    const bool pause = toolbarButton(Icon::Pause, "##Pause", paused ? "Resume (P)" : "Pause (P)",
                                     play != nullptr, width);
    if (paused)
        ImGui::PopStyleColor();
    const bool step = toolbarButton(Icon::Step, "##Step", "Step", paused, width);
    const bool stop = toolbarButton(Icon::Stop, "##Stop", "Stop (Esc)", play != nullptr, width);
    ImGui::PopStyleColor();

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
            error_.clear();
        }
    }
    catch (const std::exception& error)
    {
        engine_.stopPlay();
        error_ = error.what();
    }
}

bool Editor::routePlayInput(const PlaySession& play, const Input& input,
                            std::optional<glm::vec2> cursorUV, float aspect)
{
    const auto& scene = play.scene();
    const auto camera = scene.mainCamera();
    const bool flight = scene.tryGet<CameraControllerComponent>(camera) != nullptr;
    if (play.paused() || !camera || !input_.focused() || ImGui::GetIO().WantCaptureKeyboard ||
        ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) || input.isPressed(Key::Tab) ||
        (input_.captured() && !flight))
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
        if (flight && !input_.captured() && !ctrl)
        {
            input_.capture(true);
            input_.reset();
            return false;
        }
    }
    return input_.captured() || (!flight && cursorUV.has_value());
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
        if (!play.paused() && scene.tryGet<CameraControllerComponent>(camera))
            ImGui::TextWrapped(
                "%s", input_.captured()
                          ? "WASD / QE to move. Shift to boost. Tab releases the mouse. P pauses."
                          : "Click the viewport to fly.");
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
