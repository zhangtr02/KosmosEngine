#include "PlaySession.h"
#include "Scene/Systems/CameraSystem.h"

#include <algorithm>

PlaySession::PlaySession(const Scene& source, const CameraView& fallback)
    : scene_(source.clone()), physics_(scene_)
{
    if (!scene_.mainCamera())
    {
        const auto camera = scene_.create("Play Camera");
        CameraSystem::attach(scene_, camera, fallback);
        scene_.setMainCamera(camera);
    }
}

void PlaySession::setPaused(bool paused)
{
    paused_ = paused;
    if (paused)
        releaseInput();
}

void PlaySession::releaseInput()
{
    pendingInput_.reset();
    cameras_ = {};
}

void PlaySession::tick()
{
    constexpr float dt = static_cast<float>(fixedDeltaTime);
    if (pendingInput_)
    {
        cameras_.update(scene_, *pendingInput_, dt);
        pendingInput_->clearTransient();
    }
    physics_.update(scene_, dt);
    scene_.update(dt);
    ++ticks_;
}

void PlaySession::step()
{
    if (paused_)
        tick();
}

void PlaySession::update(double deltaTime, const Input* input)
{
    if (paused_)
        return;

    // Keep edges and relative motion until the first tick. Extra ticks only see held keys.
    if (!input)
        releaseInput();
    else if (pendingInput_)
        pendingInput_->accumulate(*input);
    else
        pendingInput_ = *input;
    if (!(deltaTime > 0))
        return;

    // Limit catch-up after a stall to 100 ms. Keep the fractional step across frames.
    constexpr int maxSteps = 6;
    accumulator_ += std::min(deltaTime, maxSteps * fixedDeltaTime);
    // A float frame interval can leave us a few nanoseconds short at a tick boundary.
    constexpr double tolerance = 1e-8;
    while (accumulator_ + tolerance >= fixedDeltaTime)
    {
        tick();
        accumulator_ = std::max(0.0, accumulator_ - fixedDeltaTime);
    }
}
