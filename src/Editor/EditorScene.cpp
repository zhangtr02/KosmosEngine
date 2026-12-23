#include "Assets/AssetPath.h"
#include "Editor.h"

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <stdexcept>
#include <utility>

namespace fs = std::filesystem;

void Editor::updateTitle()
{
    const auto name = scenePath_.empty() ? "Untitled" : pathUtf8(scenePath_.filename());
    const auto title = "Kosmos Editor - " + name + (dirty_ ? " *" : "");
    glfwSetWindowTitle(window_, title.c_str());
}

void Editor::replaceScene(SceneDocument document, fs::path path)
{
    engine_.replaceScene(std::move(document.scene));
    physicsDebug_.reset();
    scenePath_ = std::move(path);
    selected_ = {};
    inspected_ = {};
    pickPress_.reset();
    gizmo_.endDrag();
    pendingTemperature_.reset();
    stopNavigation();
    previewCamera_ = {};
    camera_.restore(document.editorCamera);
    focusScene_ = !document.editorCamera.pose && !scene_.components<ModelComponent>().empty();
    sceneJustLoaded_ = true;
    dirty_ = false;
    updateTitle();
}

bool Editor::saveScene(bool saveAs)
{
    try
    {
        const auto path =
            saveAs || scenePath_.empty() ? chooseFile(FileAction::SaveAs) : scenePath_;
        if (path.empty())
            return false;
        if (fileExtension(path) != ".kosmos")
            throw std::runtime_error("Save scenes with a .kosmos extension");
        SceneSerializer::save(scene_, camera_.state(), path,
                              [this](const ModelHandle& model)
                              {
                                  if (const auto* asset = assets_.find(model.id))
                                      return asset->source;
                                  throw std::runtime_error("Missing model source for scene object");
                              });
        scenePath_ = path;
        dirty_ = false;
        notifications_.show(NotificationType::Success, "Scene saved", pathUtf8(path.filename()));
        updateTitle();
        return true;
    }
    catch (const std::exception& error)
    {
        notifications_.show(NotificationType::Error, "Save scene failed", error.what());
        return false;
    }
}

bool Editor::drawMenuBar()
{
    FileAction action = FileAction::None;
    const bool canEdit = !engine_.playSession() && !assetLoader_.isLoading();
    if (ImGui::BeginMainMenuBar())
    {
        if (ImGui::BeginMenu("File", canEdit))
        {
            if (ImGui::MenuItem("New Scene", "Ctrl+N"))
                action = FileAction::New;
            if (ImGui::MenuItem("Open Scene...", "Ctrl+O"))
                action = FileAction::Open;
            ImGui::Separator();
            if (ImGui::MenuItem("Save", "Ctrl+S"))
                action = FileAction::Save;
            if (ImGui::MenuItem("Save As...", "Ctrl+Shift+S"))
                action = FileAction::SaveAs;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Debug"))
        {
            if (ImGui::MenuItem("Physics", nullptr, &physicsDebug_.enabled))
                physicsDebug_.reset();
            ImGui::SetItemTooltip("Show colliders. Ctrl + left-click in Play to apply an impulse.");
            ImGui::EndMenu();
        }
        drawPlayControls();
        ImGui::EndMainMenuBar();
    }
    const auto& io = ImGui::GetIO();
    if (canEdit && !engine_.playSession() && !io.WantTextInput && !gizmo_.dragging() &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup))
    {
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_N, ImGuiInputFlags_RouteGlobal))
            action = FileAction::New;
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_O, ImGuiInputFlags_RouteGlobal))
            action = FileAction::Open;
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S, ImGuiInputFlags_RouteGlobal))
            action = FileAction::Save;
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_S,
                            ImGuiInputFlags_RouteGlobal))
            action = FileAction::SaveAs;
    }
    if (glfwWindowShouldClose(window_))
    {
        engine_.stopPlay();
        glfwSetWindowShouldClose(window_, false);
        if (dirty_ && glfwGetWindowAttrib(window_, GLFW_ICONIFIED))
            glfwRestoreWindow(window_);
        if (assetLoader_.isLoading())
            assetLoader_.cancel();
        action = FileAction::Close;
    }

    if (action == FileAction::Save || action == FileAction::SaveAs)
    {
        saveScene(action == FileAction::SaveAs);
        return true;
    }
    if (dirty_ && action != FileAction::None)
    {
        pendingAction_ = action;
        action = FileAction::None;
        ImGui::OpenPopup("Unsaved changes");
    }
    if (ImGui::BeginPopupModal("Unsaved changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextUnformatted("Save changes to the current scene?");
        const bool save = ImGui::Button("Save");
        ImGui::SameLine();
        const bool discard = ImGui::Button("Discard");
        ImGui::SameLine();
        const bool cancel = ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape);
        if (save || discard || cancel)
        {
            if (discard || (save && saveScene(false)))
                action = pendingAction_;
            pendingAction_ = FileAction::None;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (action == FileAction::New)
        replaceScene({Scene(renderer_.sceneDefaults()), {}}, {});
    if (action == FileAction::Open)
        chooseImportFile(action);
    return action != FileAction::Close;
}
