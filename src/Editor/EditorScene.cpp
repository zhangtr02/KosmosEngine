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
    const auto& project = engine_.project();
    const auto title =
        "Kosmos Editor - " + (project ? project.name() + " - " : "") + name + (dirty_ ? " *" : "");
    glfwSetWindowTitle(window_, title.c_str());
}

void Editor::replaceScene(SceneDocument document, fs::path path, Project project)
{
    setPendingPlay(false);
    if (project.file() != engine_.project().file())
    {
        selectedAsset_ = metadataAsset_ = {};
        filter_[0] = '\0';
    }
    engine_.replaceScene(std::move(document.scene), std::move(project));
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

void Editor::setMainScene()
{
    try
    {
        engine_.setMainScene(scenePath_);
        notifications_.show(NotificationType::Success, "Main scene set",
                            pathUtf8(scenePath_.filename()));
    }
    catch (const std::exception& error)
    {
        notifications_.show(NotificationType::Error, "Set main scene failed", error.what());
    }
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
        // A standalone copy outside Assets must remain loadable without a project.
        const auto& project = engine_.project();
        const bool inProject = project.containsAsset(path);
        const auto paths = inProject ? project : Project{};
        const auto directory = fs::absolute(path).parent_path();
        SceneSerializer::save(scene_, camera_.state(), path,
                              [&](const ModelHandle& model)
                              {
                                  if (const auto* asset = assets_.find(model.id))
                                      return paths.reference(asset->source, directory);
                                  throw std::runtime_error("Missing model source for scene object");
                              });
        scenePath_ = path;
        dirty_ = false;
        notifications_.show(NotificationType::Success, "Scene saved", pathUtf8(path.filename()));
        updateTitle();
        if (inProject && project.mainScene().empty())
            setMainScene();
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
            if (ImGui::MenuItem("Save Scene", "Ctrl+S"))
                action = FileAction::Save;
            if (ImGui::MenuItem("Save Scene As...", "Ctrl+Shift+S"))
                action = FileAction::SaveAs;
            ImGui::Separator();
            if (ImGui::MenuItem("New Project..."))
                action = FileAction::NewProject;
            if (ImGui::MenuItem("Open Project..."))
                action = FileAction::OpenProject;
            if (engine_.project() &&
                ImGui::MenuItem("Cook Content...", nullptr, false, !cookJob_.valid()))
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

    if (action != FileAction::None)
        pendingFile_ = {action, {}};
    return processFileRequest();
}

// File commands and the scene selector share one confirmation at the frame boundary.
bool Editor::processFileRequest()
{
    const auto action = pendingFile_.action;
    if (action == FileAction::None)
        return true;
    if (action == FileAction::Save || action == FileAction::SaveAs)
    {
        pendingFile_ = {};
        saveScene(action == FileAction::SaveAs);
        return true;
    }

    setPendingPlay(false);
    if (dirty_)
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
        if (cancel || (save && !saveScene(false)))
        {
            pendingFile_ = {};
            return true;
        }
    }

    const auto request = std::exchange(pendingFile_, {});
    if (action == FileAction::CookContent)
        beginCook();
    else if (action == FileAction::New || action == FileAction::CloseProject)
        replaceScene({Scene(renderer_.sceneDefaults()), {}}, {},
                     action == FileAction::New ? engine_.project() : Project{});
    else if (action == FileAction::Open && !request.path.empty())
        beginImport(action, request.path);
    else if (action == FileAction::Open || action == FileAction::OpenProject ||
             action == FileAction::NewProject)
        chooseImportFile(action);
    return action != FileAction::Close;
}
