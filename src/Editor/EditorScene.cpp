#include "AssetPath.h"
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
    scene_ = std::move(document.scene);
    scenePath_ = std::move(path);
    selected_ = {};
    pickPress_.reset();
    gizmo_.endDrag();
    pendingTemperature_.reset();
    renderer_.sceneSettings() = document.settings;
    renderer_.resetSceneHistory();
    glfwSetInputMode(window_, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
    if (document.cameraPose)
        camera_.setPose(*document.cameraPose);
    else
        camera_ = EditorCamera{};
    frameScene_ = !document.cameraPose && !scene_.objects().empty();
    sceneJustLoaded_ = true;
    dirty_ = false;
    error_.clear();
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
        SceneSerializer::save(scene_, camera_.pose(), renderer_.sceneSettings(), path,
                              [this](const ModelHandle& model)
                              {
                                  for (const auto& asset : assets_)
                                      if (asset.model.index == model.index)
                                          return asset.source;
                                  throw std::runtime_error("Missing model source for scene object");
                              });
        scenePath_ = path;
        dirty_ = false;
        error_.clear();
        updateTitle();
        return true;
    }
    catch (const std::exception& error)
    {
        error_ = std::string("Cannot save scene: ") + error.what();
        return false;
    }
}

bool Editor::drawFileMenu()
{
    FileAction action = FileAction::None;
    if (ImGui::BeginMainMenuBar())
    {
        if (ImGui::BeginMenu("File", !importJob_.valid()))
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
        ImGui::EndMainMenuBar();
    }
    const auto& io = ImGui::GetIO();
    if (!importJob_.valid() && !io.WantTextInput && !gizmo_.dragging() &&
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
        glfwSetWindowShouldClose(window_, false);
        if (dirty_ && glfwGetWindowAttrib(window_, GLFW_ICONIFIED))
            glfwRestoreWindow(window_);
        if (importJob_.valid())
            stopImport_.store(true, std::memory_order_relaxed);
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
        replaceScene({{}, {}, renderer_.defaultSettings()}, {});
    if (action == FileAction::Open)
        startImport(action);
    return action != FileAction::Close;
}
