#pragma once

#include "Core/SceneTimings.h"
#include "Renderer/FrameGraph/TexturePool.h"
#include "Renderer/Resources/GpuGeometry.h"
#include "Renderer/Resources/GpuTextureCache.h"
#include <array>
#include <cstdint>
#include <vulkan/vulkan.h>

struct FrameProfile
{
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

    TexturePool::Stats textures;
    GpuTextureCache::Stats materialTextures;
    GpuGeometryCache::Stats geometry;
    VulkanAllocator::Stats memory;
    size_t models{}, instances{};
    size_t materials{}, materialSets{}, materialSamplers{};
    VkDeviceSize modelBufferBytes{}, modelTextureBytes{}, frameBufferBytes{};
    double clusterMs{};
    uint32_t localLights{}, clusters{}, maxLightsPerCluster{};
    uint32_t visible{}, culled{};
    uint32_t meshDraws{};
    uint64_t triangles{};
};

class FrameProfiler
{
  public:
    void initialize(VkDevice device, uint32_t validBits, float timestampPeriod);
    void destroy(VkDevice device);

    // One frame in flight: read the previous submission after its fence, then reuse the pool.
    void collect(VkDevice device);
    void beginGpu(VkCommandBuffer command);
    void endPass(VkCommandBuffer command, const char* name);

    FrameProfile current;
    const FrameProfile& lastFrame() const { return last_; }

  private:
    FrameProfile last_;
    VkQueryPool pool_{};
    bool recorded_ = false;
    double tickMs_{};
    uint64_t mask_{};
};
