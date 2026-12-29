#include "Benchmark.h"
#include "Core/FileIO.h"
#include "Core/Time.h"
#include "Runtime/Engine.h"
#include <algorithm>
#include <ctime>
#include <format>
#include <iomanip>
#include <iostream>
#include <nlohmann/json.hpp>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <utility>

namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace
{
Json distribution(std::vector<double> values)
{
    if (values.empty())
        return nullptr;
    std::ranges::sort(values);
    const size_t n = values.size();
    // Nearest rank, including captures with only one frame.
    const auto percentile = [&](size_t p)
    {
        return values[(p * n - 1) / 100];
    };
    return {{"count", n},
            {"mean", std::accumulate(values.begin(), values.end(), 0.0) / n},
            {"p50", percentile(50)},
            {"p95", percentile(95)},
            {"p99", percentile(99)},
            {"max", values.back()}};
}

std::optional<double> passTime(const FrameProfile& profile, std::string_view name)
{
    for (uint32_t i = 0; i < profile.passCount; ++i)
        if (profile.passes[i].name == name)
            return profile.passes[i].ms;
    return std::nullopt;
}

fs::path createReportDirectory(const fs::path& parent, const fs::path& scene)
{
    const auto now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char timestamp[32]{};
    std::strftime(timestamp, sizeof(timestamp), "%Y%m%d-%H%M%S", &local);
    const auto name = pathUtf8(scene.stem()) + "-" + timestamp;
    fs::create_directories(parent);
    auto directory = parent / utf8Path(name);
    // Reserve a unique directory even when two captures finish in the same second.
    for (unsigned i = 2; !fs::create_directory(directory); ++i)
        directory = parent / utf8Path(std::format("{}-{}", name, i));
    return directory;
}
} // namespace

Benchmark::Benchmark(BenchmarkSettings settings, fs::path scene)
    : settings_(settings), scene_(std::move(scene)), samples_(settings_.frames)
{
}

void Benchmark::start(Engine& engine)
{
    if (settings_.antiAliasing)
    {
        const auto mode = *settings_.antiAliasing;
        if (!engine.renderer().supportsMsaa(sampleCount(mode)))
            throw std::runtime_error("Unsupported sample count for this GPU");
        engine.renderer().settings.antiAliasing = mode;
    }
    camera_ = engine.playSession()->renderCamera();
    firstSubmission_ = engine.renderer().submissionCount() + 1;
    if (engine.renderer().deviceInfo().vsync)
        std::clog << "Immediate presentation unavailable, benchmarking with FIFO (VSync).\n";
}

std::string Benchmark::progress() const
{
    const bool warmup = rendered_ < settings_.warmup;
    const auto frame = (warmup ? rendered_ : rendered_ - settings_.warmup) + 1;
    const auto count = warmup ? settings_.warmup : settings_.frames;
    // Avoid updating the native window title on every frame.
    if (frame != 1 && frame != count && frame % 30 != 0)
        return {};
    return std::format("{} {}/{}", warmup ? "Warmup" : "Measuring", frame, count);
}

void Benchmark::collect(const FrameProfile& profile)
{
    // The slot completing now can still belong to warmup.
    const auto firstSample = firstSubmission_ + settings_.warmup;
    if (profile.submission < firstSample)
        return;
    auto& sample = samples_.at(profile.submission - firstSample);
    if (sample.profile.submission)
        throw std::runtime_error("Duplicate frame profile");
    sample.profile = profile;
}

void Benchmark::beginFrame()
{
    if (rendered_ == settings_.warmup)
        previousTime_ = monotonicSeconds();
}

bool Benchmark::endFrame(Engine& engine)
{
    const double now = monotonicSeconds();
    auto& renderer = engine.renderer();
    if (renderer.submissionCount() != firstSubmission_ + rendered_)
        throw std::runtime_error("Skipped frame during benchmark");
    if (rendered_ >= settings_.warmup)
        samples_[rendered_ - settings_.warmup].frameMs = (now - previousTime_) * 1000.0;
    previousTime_ = now;
    collect(renderer.lastFrame());
    if (++rendered_ < settings_.warmup + settings_.frames)
        return true;

    // Keep the final GPU wait and report generation outside the measured interval.
    for (const auto& profile : renderer.collectPendingProfiles())
        collect(profile);
    save(engine);
    return false;
}

void Benchmark::save(Engine& engine) const
{
    std::vector<std::string_view> passes;
    for (const auto& sample : samples_)
    {
        const auto& profile = sample.profile;
        if (!profile.submission)
            throw std::runtime_error("Incomplete benchmark capture");
        for (uint32_t i = 0; i < profile.passCount; ++i)
        {
            const std::string_view name = profile.passes[i].name;
            if (std::ranges::find(passes, name) == passes.end())
                passes.push_back(name);
        }
    }

    const auto& renderer = engine.renderer();
    const auto device = renderer.deviceInfo();
    const auto& render = engine.activeScene().rendering;
    const auto jobs = engine.jobs().stats();
    const auto& position = camera_.position;
    Json summary = {{"version", 1},
                    {"scene", pathUtf8(scene_)},
                    {"frames", settings_.frames},
                    {"warmup", settings_.warmup},
                    {"static", false},
                    {"fixedFps", 1.0 / PlaySession::fixedDeltaTime},
                    {"physicsTicks", engine.playSession()->ticks()},
                    {"gpu", device.name},
                    {"driverVersion", device.driverVersion},
                    {"width", device.width},
                    {"height", device.height},
                    {"framesInFlight", device.framesInFlight},
                    {"presentMode", device.vsync ? "FIFO" : "Immediate"},
                    {"workers", jobs.workers},
                    {"frameWorkers", jobs.frame.limit},
                    {"antiAliasing", antiAliasingName(renderer.settings.antiAliasing)},
                    {"msaa", sampleCount(renderer.settings.antiAliasing)},
                    {"gpuDriven", renderer.settings.gpuDriven},
                    {"ssr", render.ssr},
                    {"ssao", render.ssao},
                    {"shadows", render.shadows},
                    {"bloom", render.bloom},
                    {"autoExposure", camera_.settings.exposure.automatic},
                    {"startPosition", {position.x, position.y, position.z}},
                    {"passesMs", Json::object()}};

    // Only executed passes contribute to their distributions. Missing timestamps stay blank.
    std::vector<std::vector<double>> passTimes(passes.size());
    std::vector<double> frames, cpu, gpu, used, reserved, deviceUsage;
    const auto output =
        createReportDirectory(engine.project().dataDirectory() / "Benchmarks", scene_);
    writeFileAtomically(
        output / "frames.csv",
        [&](std::ostream& out)
        {
            out << "submission,frameMs,cpuMs,gpuMs,animationMs,transformMs,extractionMs,prepareMs,"
                   "recordMs,submitMs,fenceMs,acquireMs,presentMs,visible,culled,meshDraws,"
                   "triangles,"
                   "usedBytes,reservedBytes,deviceUsageBytes,budgetBytes,modelBufferBytes,"
                   "modelTextureBytes,frameBufferBytes";
            for (auto name : passes)
                out << ",\"pass." << name << "Ms\"";
            out << '\n' << std::setprecision(12);
            for (const auto& sample : samples_)
            {
                const auto& p = sample.profile;
                const auto& m = p.memory;
                frames.push_back(sample.frameMs);
                cpu.push_back(p.cpuMs());
                used.push_back(double(m.used));
                reserved.push_back(double(m.reserved));
                out << p.submission << ',' << sample.frameMs << ',' << p.cpuMs() << ',';
                if (p.passCount)
                {
                    gpu.push_back(p.gpuMs);
                    out << p.gpuMs;
                }
                out << ',' << p.scene.animationMs << ',' << p.scene.transformMs << ','
                    << p.scene.extractionMs << ',' << p.prepareMs << ',' << p.recordMs << ','
                    << p.submitMs << ',' << p.fenceMs << ',' << p.acquireMs << ',' << p.presentMs
                    << ',' << p.visible << ',' << p.culled << ',' << p.meshDraws << ','
                    << p.triangles << ',' << m.used << ',' << m.reserved << ',';
                if (m.budget)
                {
                    deviceUsage.push_back(double(m.deviceUsage));
                    out << m.deviceUsage << ',' << m.budget;
                }
                else
                    out << ',';
                out << ',' << p.modelBufferBytes << ',' << p.modelTextureBytes << ','
                    << p.frameBufferBytes;
                for (size_t i = 0; i < passes.size(); ++i)
                {
                    out << ',';
                    if (auto ms = passTime(p, passes[i]))
                    {
                        passTimes[i].push_back(*ms);
                        out << *ms;
                    }
                }
                out << '\n';
            }
        });

    const double elapsed = std::accumulate(frames.begin(), frames.end(), 0.0);
    const double fps = 1000.0 * frames.size() / elapsed;
    summary["elapsedMs"] = elapsed;
    summary["averageFps"] = fps;
    summary["frameMs"] = distribution(std::move(frames));
    summary["cpuMs"] = distribution(std::move(cpu));
    summary["gpuMs"] = distribution(std::move(gpu));
    summary["usedBytes"] = distribution(std::move(used));
    summary["reservedBytes"] = distribution(std::move(reserved));
    summary["deviceUsageBytes"] = distribution(std::move(deviceUsage));
    for (size_t i = 0; i < passes.size(); ++i)
        summary["passesMs"][passes[i]] = distribution(std::move(passTimes[i]));
    writeTextFile(output / "summary.json", summary.dump(2) + "\n");
    std::cout << std::fixed << std::setprecision(3) << settings_.frames << " frames, " << fps
              << " FPS, mean " << summary["frameMs"]["mean"].get<double>() << " ms, P95 "
              << summary["frameMs"]["p95"].get<double>() << " ms\n"
              << pathUtf8(fs::absolute(output)) << '\n';
}
