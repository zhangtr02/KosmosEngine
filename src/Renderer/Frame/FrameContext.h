#pragma once

#include "FrameResources.h"
#include "Renderer/Passes/PickingPass.h"
#include "Renderer/Profiling/FrameProfiler.h"
#include "Renderer/Vulkan/VulkanSwapchain.h"
#include <array>
#include <span>

// Resources owned by one submission until its fence signals.
class FrameContext
{
  public:
    explicit FrameContext(VulkanContext& context) : resources(context), context_(context) {}
    FrameContext(const FrameContext&) = delete;
    FrameContext& operator=(const FrameContext&) = delete;

    void initialize();
    void destroy();
    void wait() const;
    bool ready() const;
    bool acquire(const VulkanSwapchain& swapchain);
    void beginCommands() const;
    void endCommands() const;
    // Returns true when the swapchain needs recreation on the next drawable frame.
    bool submitAndPresent(const VulkanSwapchain& swapchain);

    FrameResources resources;
    FrameProfiler profiler;
    PickingPass picking;
    bool metered = false;
    uint64_t submission = 0;
    VkCommandBuffer command{};
    VkFence fence{};
    uint32_t imageIndex{};

  private:
    VulkanContext& context_;
    VkCommandPool commandPool_{};
    VkSemaphore acquired_{};
    bool suboptimal_ = false;
};

// Frame slots rotate independently of swapchain images. Only a successful submit advances.
class FrameQueue
{
  public:
    FrameQueue(VulkanContext& context, uint32_t count);
    void initialize();
    void destroy();
    FrameContext& current() { return slots_[index_]; }
    std::span<FrameContext> slots() { return {slots_.data(), count_}; }
    void waitAll();
    uint64_t nextSubmission() const { return submitted_ + 1; }
    void advance();

  private:
    std::array<FrameContext, 2> slots_;
    uint32_t count_;
    uint32_t index_ = 0;
    uint64_t submitted_ = 0;
};
