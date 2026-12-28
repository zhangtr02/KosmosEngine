#pragma once

#include "Benchmark.h"
#include "Platform/GlfwInput.h"
#include "Scene/EditorCameraState.h"
#include <filesystem>
#include <optional>
#include <string>

class Engine;
class PlaySession;
class Project;

class Player
{
  public:
    Player(Window& window, Engine& engine, const std::filesystem::path& path, Project project,
           std::optional<BenchmarkSettings> benchmark);
    bool frame(float deltaTime);

  private:
    bool prepareScene(float aspect);
    bool routeInput(PlaySession& play, const Input& input);

    Window& window_;
    Engine& engine_;
    GlfwInput input_;
    std::string title_;
    EditorCameraState fallback_;
    std::optional<Benchmark> benchmark_;
};
