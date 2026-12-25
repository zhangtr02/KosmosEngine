#include "PlaySession.h"
#include "Scene/Systems/CameraSystem.h"

#include <algorithm>

PlaySession::PlaySession(const Scene& source, const CameraView& fallback,
                         SceneUpdateContext& update, const PhysicsShapeCache* shapes)
    : sceneUpdate_(update), scene_(source.clone()), physics_(scene_, shapes)
{
    if (!scene_.mainCamera())
    {
        const auto camera = scene_.create("Play Camera");
        CameraSystem::attach(scene_, camera, fallback);
        scene_.setMainCamera(camera);
    }
    resetInterpolation();
}

void PlaySession::setInterpolationEnabled(bool enabled)
{
    if (interpolationEnabled_ == enabled)
        return;
    interpolationEnabled_ = enabled;
    resetInterpolation();
}

void PlaySession::resetInterpolation()
{
    interpolation_ = {};
    if (interpolationEnabled_ && !paused_)
        interpolation_.capture(scene_);
}

float PlaySession::interpolationAlpha() const
{
    return paused_ || !interpolationEnabled_ ? 1.0f
                                             : static_cast<float>(accumulator_ / fixedDeltaTime);
}

RenderTransforms PlaySession::renderTransforms() const
{
    return interpolation_.sample(scene_, interpolationAlpha());
}

CameraView PlaySession::renderCamera() const
{
    const auto camera = scene_.mainCamera();
    return CameraSystem::getView(scene_, camera, renderTransforms().world(camera));
}

bool PlaySession::needsMouseCapture() const
{
    return CharacterSystem::controlledCharacter(scene_) ||
           scene_.tryGet<CameraControllerComponent>(scene_.mainCamera());
}

void PlaySession::setPaused(bool paused)
{
    events_.clear();
    paused_ = paused;
    resetInterpolation();
    if (paused)
        releaseInput();
}

void PlaySession::releaseInput()
{
    if (pendingInput_)
        characters_.releaseInput();
    pendingInput_.reset();
    cameras_ = {};
}

void PlaySession::tick(const BeforePhysics& beforePhysics)
{
    constexpr float dt = static_cast<float>(fixedDeltaTime);
    motion_.update(scene_, double(ticks_ + 1) * fixedDeltaTime);
    if (pendingInput_ && !CharacterSystem::controlledCharacter(scene_))
        cameras_.update(scene_, *pendingInput_, dt);
    physics_.syncBodies(scene_, dt);
    characters_.update(scene_, physics_, pendingInput_ ? &*pendingInput_ : nullptr, dt);
    if (pendingInput_)
        pendingInput_->clearTransient();
    if (beforePhysics)
        beforePhysics(physics_);
    physics_.step(scene_, dt);
    const auto events = physics_.events();
    events_.insert(events_.end(), events.begin(), events.end());
    scene_.update(dt, sceneUpdate_);
    if (interpolationEnabled_ && !paused_)
        interpolation_.capture(scene_);
    ++ticks_;
}

void PlaySession::step()
{
    if (paused_)
    {
        events_.clear();
        tick({});
    }
}

void PlaySession::update(double deltaTime, const Input* input, const BeforePhysics& beforePhysics)
{
    events_.clear();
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
        tick(beforePhysics);
        accumulator_ = std::max(0.0, accumulator_ - fixedDeltaTime);
    }
}
