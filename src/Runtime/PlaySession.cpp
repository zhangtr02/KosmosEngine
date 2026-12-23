#include "PlaySession.h"
#include "Scene/Systems/CameraSystem.h"

#include <algorithm>

PlaySession::PlaySession(const Scene& source, const CameraView& fallback) : scene_(source.clone())
{
    if (!scene_.mainCamera())
    {
        const auto camera = scene_.create("Play Camera");
        CameraSystem::attach(scene_, camera, fallback);
        scene_.setMainCamera(camera);
    }
}

void PlaySession::tick()
{
    scene_.update(static_cast<float>(fixedDeltaTime));
    ++ticks_;
}

void PlaySession::step()
{
    if (paused_)
        tick();
}

void PlaySession::update(double deltaTime)
{
    if (paused_ || !(deltaTime > 0))
        return;

    // Limit catch-up after a stall to 100 ms. Keep the fractional step across frames.
    constexpr int maxSteps = 6;
    accumulator_ += std::min(deltaTime, maxSteps * fixedDeltaTime);
    while (accumulator_ >= fixedDeltaTime)
    {
        tick();
        accumulator_ -= fixedDeltaTime;
    }
}
