#pragma once

#include "Core/SceneTimings.h"
#include <array>
#include <cstddef>
#include <cstdint>

struct TexturePoolStats
{
    uint32_t logical{}, physical{};
    uint64_t bytes{}; // Includes idle images.
};

struct TextureStats
{
    size_t images{}, references{};
    uint64_t bytes{}, savedBytes{};
    // Cumulative work since renderer startup.
    size_t uploads{}, hits{};
    uint64_t uploadedBytes{};
};

struct GeometryStats
{
    size_t count{}, references{};
    uint64_t bytes{}, savedBytes{};
};

struct MemoryStats
{
    // All allocator-managed heaps. Driver usage and budget refer to device-local heaps only.
    uint64_t used{}, reserved{}, deviceUsage{}, budget{};
    uint32_t allocations{}, blocks{};
};

struct FrameProfile
{
    uint64_t submission{}; // Zero until this frame has been submitted.
    // CPU wall times on the render thread, in milliseconds. Keep blocking calls separate.
    SceneTimings scene;
    // These three stages are already included in prepareMs.
    double renderableMs{}, shadowMs{}, queueMs{};
    double prepareMs{}, recordMs{}, submitMs{};
    double fenceMs{}, acquireMs{}, presentMs{};
    double cpuMs() const
    {
        return scene.animationMs + scene.transformMs + scene.extractionMs + prepareMs + recordMs +
               submitMs;
    }

    struct Pass
    {
        const char* name;
        double ms;
    };
    static constexpr uint32_t maxPasses = 16;
    std::array<Pass, maxPasses> passes{};
    uint32_t passCount{};
    double gpuMs{};

    TexturePoolStats textures;
    TextureStats materialTextures;
    GeometryStats geometry;
    MemoryStats memory;
    size_t models{}, instances{};
    size_t materials{}, materialSets{}, materialSamplers{};
    uint64_t modelBufferBytes{}, modelTextureBytes{}, frameBufferBytes{};
    double clusterMs{};
    uint32_t localLights{}, clusters{}, maxLightsPerCluster{};
    uint32_t visible{}, culled{};
    uint32_t meshDraws{};
    uint64_t triangles{};
};
