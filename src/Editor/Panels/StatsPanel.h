#pragma once

#include "Renderer/Profiling/FrameProfile.h"

class JobSystem;

class StatsPanel
{
  public:
    void draw(const FrameProfile& frame, const JobSystem& jobs, float uiScale);

  private:
    FrameProfile profile_;
    double nextProfileUpdate_ = 0;
};
