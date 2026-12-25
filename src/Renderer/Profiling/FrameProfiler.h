#pragma once

#include "FrameProfile.h"
#include <vulkan/vulkan.h>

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
