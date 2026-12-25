#pragma once

#include "FrameResources.h"
#include "Renderer/Profiling/FrameProfiler.h"
#include "Renderer/Vulkan/VulkanSwapchain.h"

// One frame in flight. Resources and readbacks are reusable only after wait().
class FrameContext
{
  public:
    explicit FrameContext(VulkanContext& context) : resources(context), context_(context) {}
    FrameContext(const FrameContext&) = delete;
    FrameContext& operator=(const FrameContext&) = delete;

    void initialize();
    void destroy();
    void wait() const;
    bool acquire(const VulkanSwapchain& swapchain);
    void beginCommands() const;
    void endCommands() const;
    // Returns true when the swapchain needs recreation on the next drawable frame.
    bool submitAndPresent(const VulkanSwapchain& swapchain);

    FrameResources resources;
    FrameProfiler profiler;
    VkCommandBuffer command{};
    VkFence fence{};
    uint32_t imageIndex{};

  private:
    VulkanContext& context_;
    VkCommandPool commandPool_{};
    VkSemaphore acquired_{};
    bool suboptimal_ = false;
};
