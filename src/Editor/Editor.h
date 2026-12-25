#pragma once

#include "Panels/AssetsPanel.h"
#include "Panels/Inspector.h"
#include "Panels/ScenePanel.h"
#include "Panels/StatsPanel.h"
#include "Play/PlayMode.h"
#include "SceneEditing.h"
#include "UI/ImGuiBackend.h"
#include "Viewport/EditorViewport.h"
#include "Viewport/PhysicsDebug.h"
#include "Workspace.h"

struct EditorLayout;

class Editor
{
  public:
    Editor(GLFWwindow* window, Engine& engine);
    Editor(const Editor&) = delete;
    Editor& operator=(const Editor&) = delete;
    bool frame(float deltaTime);

  private:
    bool applyWorkspaceChanges();
    void updateTitle();
    bool drawMenuBar(bool sceneLoaded);
    bool processFileRequest();
    void drawPanels(const EditorLayout& layout, float aspect, float uiScale);
    void renderScene(VkRect2D viewport);

    GLFWwindow* window_;
    Engine& engine_;
    GlfwInput input_;
    ImGuiBackend ui_;
    NotificationManager notifications_;
    Selection selection_;
    SceneEditing editing_;
    Workspace workspace_;
    PhysicsDebug physicsDebug_;
    PlayMode play_;
    EditorViewport viewport_;
    ScenePanel scenePanel_;
    StatsPanel statsPanel_;
    AssetsPanel assetsPanel_;
    Inspector inspector_;
};
