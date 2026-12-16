#include "FrameProfiler.h"

namespace
{
// Adjacent passes share a timestamp at their boundary.
constexpr uint32_t queryCount = 1 + FrameProfile::maxPasses;
}

void FrameProfiler::initialize(VkDevice device, uint32_t validBits, float timestampPeriod)
{
    if (!validBits)
        return;

    tickMs_ = timestampPeriod * 1e-6; // Nanoseconds per tick to milliseconds.
    mask_ = UINT64_MAX >> (64 - validBits);

    VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = queryCount;
    if (vkCreateQueryPool(device, &info, nullptr, &pool_) != VK_SUCCESS)
        pool_ = VK_NULL_HANDLE; // CPU timing still works without GPU timestamps.
}

void FrameProfiler::destroy(VkDevice device)
{
    vkDestroyQueryPool(device, pool_, nullptr);
    pool_ = VK_NULL_HANDLE;
}

void FrameProfiler::beginGpu(VkCommandBuffer command)
{
    recorded_ = true;
    if (!pool_)
        return;
    vkCmdResetQueryPool(command, pool_, 0, queryCount);
    vkCmdWriteTimestamp2(command, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, pool_, 0);
}

void FrameProfiler::endPass(VkCommandBuffer command, const char* name)
{
    if (!pool_ || current.passCount == current.passes.size())
        return;
    current.passes[current.passCount++].name = name;
    vkCmdWriteTimestamp2(command, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, pool_, current.passCount);
}

void FrameProfiler::collect(VkDevice device)
{
    // A swapchain resize can skip recording altogether.
    if (!recorded_)
    {
        current = {};
        return;
    }
    recorded_ = false;
    if (current.passCount)
    {
        std::array<uint64_t, queryCount> ticks{};
        const auto result = vkGetQueryPoolResults(device, pool_, 0, current.passCount + 1,
                                                   sizeof(ticks), ticks.data(), sizeof(uint64_t),
                                                   VK_QUERY_RESULT_64_BIT);
        if (result != VK_SUCCESS)
            current.passCount = 0;
        for (uint32_t i = 0; i < current.passCount; ++i)
        {
            // Subtract modulo the queue's timestamp width to handle counter wraparound.
            const double ms = double((ticks[i + 1] - ticks[i]) & mask_) * tickMs_;
            current.passes[i].ms = ms;
            current.gpuMs += ms;
        }
    }
    last_ = current;
    current = {};
}
