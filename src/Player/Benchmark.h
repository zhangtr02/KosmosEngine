#pragma once

#include "Core/Rendering/CameraSettings.h"
#include "Renderer/Profiling/FrameProfile.h"
#include "Renderer/RendererSettings.h"
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

class Engine;

struct BenchmarkSettings
{
    uint32_t warmup = 150;
    uint32_t frames = 600;
    std::optional<AntiAliasing> antiAliasing;
};

// One capture per Player process. Simulation time is independent of the measured wall clock.
class Benchmark
{
  public:
    Benchmark(BenchmarkSettings settings, std::filesystem::path scene);
    void start(Engine& engine);
    std::string progress() const;
    void beginFrame();
    bool endFrame(Engine& engine);

  private:
    struct Sample
    {
        double frameMs{};
        FrameProfile profile;
    };
    void collect(const FrameProfile& profile);
    void save(Engine& engine) const;

    BenchmarkSettings settings_;
    std::filesystem::path scene_;
    CameraView camera_{};
    uint64_t firstSubmission_{};
    uint32_t rendered_{};
    double previousTime_{};
    std::vector<Sample> samples_;
};
