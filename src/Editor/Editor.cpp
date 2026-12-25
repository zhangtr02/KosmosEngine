#include "Editor.h"
#include "Core/FileIO.h"
#include "Notifications/NotificationView.h"
#include "UI/EditorLayout.h"
#include <GLFW/glfw3.h>

Editor::Editor(GLFWwindow* window, Engine& engine)
    : window_(window), engine_(engine), input_(window), ui_(window, engine.renderer()),
      editing_(engine.scene(), selection_, notifications_),
      workspace_(window, engine, editing_, notifications_),
      play_(engine, input_, notifications_, physicsDebug_), viewport_(editing_, input_),
      scenePanel_(editing_, workspace_, notifications_),
      assetsPanel_(engine.assets(), selection_, notifications_),
      inspector_(editing_, engine.renderer(), engine.physicsShapes())
{
    glfwSetWindowSizeLimits(window_, 680, 420, GLFW_DONT_CARE, GLFW_DONT_CARE);
    updateTitle();
}

void Editor::updateTitle()
{
    const auto name =
        workspace_.scenePath().empty() ? "Untitled" : pathUtf8(workspace_.scenePath().filename());
    const auto& project = engine_.project();
    const auto title = "Kosmos Editor - " + (project ? project.name() + " - " : "") + name +
                       (editing_.modified() ? " *" : "");
    glfwSetWindowTitle(window_, title.c_str());
}

bool Editor::applyWorkspaceChanges()
{
    const auto changes = workspace_.takeChanges();
    if (changes.saved || changes.loadedCamera)
        updateTitle();
    if (changes.importedAsset.value)
    {
        selection_.asset = changes.importedAsset;
        assetsPanel_.clearFilter();
    }
    if (!changes.loadedCamera)
        return false;
    if (changes.projectChanged)
    {
        selection_.asset = {};
        assetsPanel_.reset();
    }
    selection_.entity = {};
    inspector_.reset();
    viewport_.reset(*changes.loadedCamera);
    play_.cancelPending();
    physicsDebug_.reset();
    return true;
}

bool Editor::frame(float deltaTime)
{
    const float uiScale = ui_.beginFrame(input_.captured());
    const auto input = input_.sample();
    notifications_.tick(deltaTime);
    workspace_.update();
    bool sceneLoaded = applyWorkspaceChanges();
    if (selection_.entity && !engine_.scene().entities().isAlive(selection_.entity))
        selection_.entity = {};
    viewport_.validatePreview();

    const bool wasPlaying = engine_.playSession() != nullptr;
    if (!wasPlaying)
        play_.prepare();
    if (!drawMenuBar(sceneLoaded))
    {
        ImGui::EndFrame();
        return false;
    }
    // A new scene can also be created synchronously from the menu.
    sceneLoaded |= applyWorkspaceChanges();
    const bool wasModified = editing_.modified();
    const auto layout = panelLayout(ImGui::GetIO().DisplaySize, uiScale);
    const ViewportArea area(layout.viewport, input, workspace_.opening(), uiScale);
    // Show the exact loaded or restored pose before advancing the new scene.
    const bool advance = !sceneLoaded && wasPlaying == (engine_.playSession() != nullptr);
    if (auto* session = engine_.playSession())
        play_.update(*session, deltaTime, input, area.cursorUV, area.aspect, advance);
    else if (advance)
        engine_.update(deltaTime);
    const bool playing = engine_.playSession() != nullptr;
    const bool switching = wasPlaying != playing;
    if (switching)
    {
        physicsDebug_.reset();
        viewport_.cancelInteraction();
        input_.reset();
    }
    const bool editing = !playing && !switching;
    const auto pickResult = editing ? engine_.renderer().takePickResult() : std::nullopt;
    viewport_.update(input, deltaTime, area, editing, pickResult);
    drawPanels(layout, area.aspect, uiScale);
    if (wasModified != editing_.modified())
        updateTitle();
    NotificationView::draw(notifications_, uiScale);
    ImGui::Render();
    renderScene(area.pixels);
    return true;
}

void Editor::drawPanels(const EditorLayout& layout, float aspect, float uiScale)
{
    const auto* play = engine_.playSession();
    const bool opening = workspace_.opening();
    const bool readOnly = opening || play;
    ImGui::BeginDisabled(readOnly);
    if (beginPanel("Scene", layout.scene, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_MenuBar))
    {
        if (const auto focus =
                scenePanel_.draw(engine_.activeScene(), viewport_.activeView(), readOnly))
            viewport_.focusEntity(focus, aspect);
    }
    ImGui::End();
    ImGui::EndDisabled();
    if (beginPanel("Stats", layout.stats))
        statsPanel_.draw(engine_.renderer().lastFrame(), engine_.jobs(), uiScale);
    ImGui::End();
    ImGui::BeginDisabled(readOnly);
    if (beginPanel("Assets", layout.assets))
    {
        if (const auto focus = assetsPanel_.draw(workspace_, editing_))
            viewport_.focusEntity(focus, aspect);
    }
    ImGui::End();
    ImGui::EndDisabled();

    if (!play)
        viewport_.drawTools(engine_.assets().models().empty());
    bool editingLightAngle = false;
    ImGui::BeginDisabled(opening);
    if (beginPanel(play ? "Details" : "##Inspector", layout.details,
                   play ? 0 : ImGuiWindowFlags_NoTitleBar))
    {
        if (play)
            play_.drawDetails(*play, selection_.entity);
        else
            inspector_.draw(viewport_.cameraSettings(), viewport_.previewing(), editingLightAngle);
    }
    ImGui::End();
    ImGui::EndDisabled();

    viewport_.drawGizmos(play, physicsDebug_, editingLightAngle);
}

void Editor::renderScene(VkRect2D viewport)
{
    const auto overlay = [this](VkCommandBuffer command)
    {
        ui_.render(command);
    };
    if (engine_.playSession())
        engine_.renderMainCamera(viewport, overlay);
    else
        engine_.render(viewport_.activeView(), viewport,
                       viewport_.previewing() ? Entity{} : selection_.entity, overlay,
                       viewport_.pickPixel());
}
