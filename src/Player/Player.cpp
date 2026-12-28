#include "Player.h"
#include "Assets/AssetPath.h"
#include "Runtime/Camera/ViewportCamera.h"
#include "Runtime/Engine.h"

#include "Platform/Window.h"
#include <iostream>
#include <stdexcept>
#include <utility>

Player::Player(Window& window, Engine& engine, const std::filesystem::path& path, Project project,
               std::optional<BenchmarkSettings> benchmark)
    : window_(window), engine_(engine), input_(window),
      title_(benchmark ? "Kosmos Benchmark - " + pathUtf8(path.stem())
                       : "Kosmos Player - " + pathUtf8(path.filename()))
{
    if (benchmark)
        benchmark_.emplace(*benchmark, path);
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
    }
    const auto physics = engine_.preparePhysics();
    if (physics.state == PhysicsPreparation::Failed)
        throw std::runtime_error(physics.error);
    if (physics.state == PhysicsPreparation::Building)
    {
        window_.setTitle("Kosmos Player - Preparing physics");
        return false;
    }

    ViewportCamera camera;
    camera.restore(fallback_);
    const auto& scene = engine_.scene();
    if (!scene.mainCamera() && !fallback_.pose && !scene.components<ModelComponent>().empty())
        camera.frameScene(scene, aspect);
    engine_.jobs().setMode(JobSystem::Mode::Interactive);
    engine_.startPlay(camera.cameraView());
    if (benchmark_)
    {
        benchmark_->start(engine_);
        return true;
    }
    input_.reset();
    input_.capture(engine_.playSession()->needsMouseCapture());
    window_.setTitle(title_.c_str());
    std::clog << title_ << " ready\n";
    return true;
}

bool Player::routeInput(PlaySession& play, const Input& input)
{
    if (input.isPressed(Key::P))
    {
        play.setPaused(!play.paused());
        window_.setTitle(play.paused() ? "Kosmos Player - Paused" : title_.c_str());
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
    if (window_.shouldClose() || input.isPressed(Key::Escape))
    {
        if (benchmark_)
            throw std::runtime_error("Benchmark canceled");
        return false;
    }

    const auto size = window_.framebufferSize();
    const bool loading = !engine_.playSession();
    if (loading && !prepareScene(float(size.x) / float(size.y)))
    {
        // Poll asynchronous jobs without busy waiting or blocking close requests.
        window_.waitEvents(1.0 / 60.0);
        return true;
    }
    if (benchmark_)
    {
        if (const auto progress = benchmark_->progress(); !progress.empty())
            window_.setTitle((title_ + " - " + progress).c_str());
        benchmark_->beginFrame();
        engine_.update(static_cast<float>(PlaySession::fixedDeltaTime));
    }
    else if (!loading)
    {
        const bool active = routeInput(*engine_.playSession(), input);
        engine_.update(deltaTime, active ? &input : nullptr);
    }

    if (!engine_.renderMainCamera({{0, 0}, size}))
        throw std::runtime_error("No active camera");
    return !benchmark_ || benchmark_->endFrame(engine_);
}
