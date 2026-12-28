#pragma once

#include "FrameProfile.h"
#include <vulkan/vulkan.h>

class FrameProfiler
{
  public:
    void initialize(VkDevice device, uint32_t validBits, float timestampPeriod);
    void destroy(VkDevice device);

    // Read this slot's submission after its fence, then reuse the query pool.
    void collect(VkDevice device, FrameProfile& completed);
    void beginGpu(VkCommandBuffer command);
    void endPass(VkCommandBuffer command, const char* name);

    FrameProfile current;

  private:
    VkQueryPool pool_{};
    bool recorded_ = false;
    double tickMs_{};
    uint64_t mask_{};
};
