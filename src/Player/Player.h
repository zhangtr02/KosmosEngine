#pragma once

#include "Input/GlfwInput.h"
#include "Scene/EditorCameraState.h"
#include <filesystem>
#include <string>

class Engine;
class PlaySession;
class Project;

class Player
{
  public:
    Player(GLFWwindow* window, Engine& engine, const std::filesystem::path& path, Project project);
    bool frame(float deltaTime);

  private:
    bool prepareScene(float aspect);
    bool routeInput(PlaySession& play, const Input& input);

    GLFWwindow* window_;
    Engine& engine_;
    GlfwInput input_;
    std::string title_;
    EditorCameraState fallback_;
};
