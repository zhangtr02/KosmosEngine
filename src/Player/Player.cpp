#include "Player.h"
#include "Assets/AssetPath.h"
#include "Runtime/Engine.h"
#include "Runtime/Camera/ViewportCamera.h"

#include <GLFW/glfw3.h>
#include <iostream>
#include <stdexcept>
#include <utility>

Player::Player(GLFWwindow* window, Engine& engine, const std::filesystem::path& path,
               Project project)
    : window_(window), engine_(engine), input_(window),
      title_("Kosmos Player - " + pathUtf8(path.filename()))
{
    engine_.jobs().setMode(JobSystem::Mode::Throughput);
    engine_.assetLoader().openScene(path, std::move(project));
}

bool Player::prepareScene(float aspect)
{
    auto& loader = engine_.assetLoader();
    if (loader.isLoading())
    {
        auto result = loader.poll();
        if (!result)
            return false;
        if (!result->document)
            throw std::runtime_error("Scene loading canceled");
        fallback_ = result->document->editorCamera;
        engine_.replaceScene(std::move(result->document->scene), std::move(result->project));
        glfwSetWindowTitle(window_, "Kosmos Player - Preparing physics");
    }
    const auto physics = engine_.preparePhysics();
    if (physics.state == PhysicsPreparation::Failed)
        throw std::runtime_error(physics.error);
    if (physics.state == PhysicsPreparation::Building)
        return false;

    // PlaySession only uses this view when the scene has no main camera.
    ViewportCamera camera;
    camera.restore(fallback_);
    const auto& scene = engine_.scene();
    if (!scene.mainCamera() && !fallback_.pose && !scene.components<ModelComponent>().empty())
        camera.frameScene(scene, aspect);
    engine_.jobs().setMode(JobSystem::Mode::Interactive);
    engine_.startPlay(camera.cameraView());
    input_.reset();
    input_.capture(engine_.playSession()->needsMouseCapture());
    glfwSetWindowTitle(window_, title_.c_str());
    std::clog << title_ << " ready\n";
    return true;
}

bool Player::routeInput(PlaySession& play, const Input& input)
{
    if (input.isPressed(Key::P))
    {
        play.setPaused(!play.paused());
        glfwSetWindowTitle(window_, play.paused() ? "Kosmos Player - Paused" : title_.c_str());
        input_.reset();
        input_.capture(!play.paused() && play.needsMouseCapture());
        return false;
    }
    if (!input_.focused() || play.paused())
        return false;
    if (input.isPressed(Key::Tab))
    {
        input_.capture(false);
        input_.reset();
        return false;
    }
    if (!play.needsMouseCapture())
    {
        input_.capture(false);
        return true;
    }
    if (input_.captured())
        return true;
    if (input.isPressed(MouseButton::Left))
    {
        input_.capture(true);
        input_.reset();
    }
    return false;
}

bool Player::frame(float deltaTime)
{
    const auto input = input_.sample();
    if (glfwWindowShouldClose(window_) || input.isPressed(Key::Escape))
        return false;

    int width, height;
    glfwGetFramebufferSize(window_, &width, &height);
    if (width == 0 || height == 0 || glfwGetWindowAttrib(window_, GLFW_ICONIFIED))
    {
        glfwWaitEvents();
        return true;
    }

    if (!engine_.playSession())
    {
        if (!prepareScene(float(width) / float(height)))
        {
            // Poll asynchronous jobs without busy waiting or blocking close requests.
            glfwWaitEventsTimeout(1.0 / 60.0);
            return true;
        }
    }
    else
    {
        const bool active = routeInput(*engine_.playSession(), input);
        engine_.update(deltaTime, active ? &input : nullptr);
    }

    if (!engine_.renderMainCamera({{0, 0}, {uint32_t(width), uint32_t(height)}}))
        throw std::runtime_error("No active camera");
    return true;
}
