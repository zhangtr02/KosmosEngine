#pragma once

#include "Core/Rendering/SceneRenderSettings.h"
#include <cstdint>
#include <vector>

class JobSystem;

class ColorGrading
{
  public:
    static constexpr uint32_t lutSize = 64;
    static std::vector<uint64_t> makeLut(WhiteBalance balance, JobSystem& jobs);
};
