#include "Editor.h"

#include <GLFW/glfw3.h>
#include <imgui.h>

bool Editor::drawMenuBar(bool sceneLoaded)
{
    FileAction action = FileAction::None;
    const bool canEdit = !engine_.playSession() && !workspace_.loading();
    if (ImGui::BeginMainMenuBar())
    {
        if (ImGui::BeginMenu("File", canEdit))
        {
            if (ImGui::MenuItem("New Scene", "Ctrl+N"))
                action = FileAction::NewScene;
            if (ImGui::MenuItem("Open Scene...", "Ctrl+O"))
                action = FileAction::OpenScene;
            if (ImGui::MenuItem("Save Scene", "Ctrl+S"))
                action = FileAction::SaveScene;
            if (ImGui::MenuItem("Save Scene As...", "Ctrl+Shift+S"))
                action = FileAction::SaveSceneAs;
            ImGui::Separator();
            if (ImGui::MenuItem("New Project..."))
                action = FileAction::NewProject;
            if (ImGui::MenuItem("Open Project..."))
                action = FileAction::OpenProject;
            if (engine_.project() &&
                ImGui::MenuItem("Cook Content...", nullptr, false, !workspace_.cooking()))
                action = FileAction::CookContent;
            if (engine_.project() && ImGui::MenuItem("Close Project"))
                action = FileAction::CloseProject;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Debug"))
        {
            if (ImGui::MenuItem("Physics", nullptr, &physicsDebug_.enabled))
                physicsDebug_.reset();
            ImGui::SetItemTooltip("Show colliders. Ctrl + left-click in Play to apply an impulse.");
            ImGui::EndMenu();
        }
        play_.drawToolbar(workspace_, viewport_, sceneLoaded, glfwWindowShouldClose(window_));
        ImGui::EndMainMenuBar();
    }
    const auto& io = ImGui::GetIO();
    if (canEdit && !engine_.playSession() && !io.WantTextInput && !viewport_.dragging() &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup))
    {
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_N, ImGuiInputFlags_RouteGlobal))
            action = FileAction::NewScene;
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_O, ImGuiInputFlags_RouteGlobal))
            action = FileAction::OpenScene;
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S, ImGuiInputFlags_RouteGlobal))
            action = FileAction::SaveScene;
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_S,
                            ImGuiInputFlags_RouteGlobal))
            action = FileAction::SaveSceneAs;
    }
    if (glfwWindowShouldClose(window_))
    {
        engine_.stopPlay();
        glfwSetWindowShouldClose(window_, false);
        if (editing_.modified() && glfwGetWindowAttrib(window_, GLFW_ICONIFIED))
            glfwRestoreWindow(window_);
        if (workspace_.loading())
            workspace_.cancelImport();
        action = FileAction::Exit;
    }

    if (action != FileAction::None)
        workspace_.request(action);
    return processFileRequest();
}

// File commands and the scene selector share one confirmation at the frame boundary.
bool Editor::processFileRequest()
{
    const auto action = workspace_.pending();
    if (action == FileAction::None)
        return true;

    if (action != FileAction::SaveScene && action != FileAction::SaveSceneAs)
        play_.cancelPending();
    if (workspace_.needsConfirmation())
    {
        constexpr auto title = "Unsaved changes";
        if (!ImGui::IsPopupOpen(title))
            ImGui::OpenPopup(title);
        if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
            return true;

        ImGui::TextUnformatted("Save changes to the current scene?");
        const bool save = ImGui::Button("Save");
        ImGui::SameLine();
        const bool discard = ImGui::Button("Discard");
        ImGui::SameLine();
        const bool cancel = ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape);
        const bool answered = save || discard || cancel;
        if (answered)
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        if (!answered)
            return true;
        if (cancel || (save && !workspace_.saveScene(viewport_.cameraState())))
        {
            workspace_.cancelRequest();
            return true;
        }
    }
    return workspace_.executeRequest(viewport_.cameraState());
}
