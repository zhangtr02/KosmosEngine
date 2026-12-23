#pragma once

#include "Scene/Scene.h"
#include <cstdint>

// One session owns one simulation. Destroying it leaves the source scene untouched.
class PlaySession
{
  public:
    PlaySession(const Scene& source, const CameraView& fallback);
    Scene& scene() { return scene_; }
    const Scene& scene() const { return scene_; }

    static constexpr double fixedDeltaTime = 1.0 / 60.0;
    uint64_t ticks() const { return ticks_; }
    bool paused() const { return paused_; }
    void setPaused(bool paused) { paused_ = paused; }
    void step();
    void update(double deltaTime);

  private:
    void tick();

    Scene scene_;
    double accumulator_ = 0;
    uint64_t ticks_ = 0;
    bool paused_ = false;
};
