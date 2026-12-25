#pragma once

#include "Input/Input.h"
#include "Runtime/Camera/CameraControllerSystem.h"
#include "Runtime/Simulation/CharacterSystem.h"
#include "Runtime/Simulation/MotionSystem.h"
#include "Runtime/Simulation/PhysicsSystem.h"
#include "Runtime/Simulation/TransformInterpolation.h"
#include "Scene/Scene.h"
#include <cstdint>
#include <functional>
#include <optional>

// One session owns one simulation. Destroying it leaves the source scene untouched.
class PlaySession
{
  public:
    PlaySession(const Scene& source, const CameraView& fallback, SceneUpdateContext& update,
                const PhysicsShapeCache* shapes = nullptr);
    Scene& scene() { return scene_; }
    const Scene& scene() const { return scene_; }

    const CharacterSystem& characters() const { return characters_; }
    PhysicsSystem& physics() { return physics_; }
    const PhysicsSystem& physics() const { return physics_; }
    // All fixed steps from the last update or manual step, in simulation order.
    std::span<const PhysicsEvent> events() const { return events_; }
    // Runs after transform sync and before integration. The callback is borrowed for one frame.
    using BeforePhysics = std::function<void(PhysicsSystem&)>;

    static constexpr double fixedDeltaTime = 1.0 / 60.0;
    uint64_t ticks() const { return ticks_; }
    bool needsMouseCapture() const;
    bool paused() const { return paused_; }
    void setPaused(bool paused);

    void setInterpolationEnabled(bool enabled);
    void resetInterpolation(); // After a teleport or camera cut.
    float interpolationAlpha() const;
    RenderTransforms renderTransforms() const;
    CameraView renderCamera() const;

    void step();
    // Null releases control immediately. An empty snapshot lets movement decelerate.
    void update(double deltaTime, const Input* input = nullptr,
                const BeforePhysics& beforePhysics = {});

  private:
    void tick(const BeforePhysics& beforePhysics);
    void releaseInput();

    SceneUpdateContext& sceneUpdate_;
    Scene scene_;
    PhysicsSystem physics_;
    std::vector<PhysicsEvent> events_;
    std::optional<Input> pendingInput_;
    CameraControllerSystem cameras_;
    CharacterSystem characters_;
    MotionSystem motion_;
    TransformInterpolation interpolation_;
    bool interpolationEnabled_ = true;
    double accumulator_ = 0;
    uint64_t ticks_ = 0;
    bool paused_ = false;
};
