#include "FrameContext.h"
#include "Core/Time.h"

void FrameContext::initialize()
{
    resources.initialize();
    profiler.initialize(context_.device, context_.timestampBits, context_.timestampPeriod);

    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool.queueFamilyIndex = context_.graphicsFamily;
    checkVk(vkCreateCommandPool(context_.device, &pool, nullptr, &commandPool_),
            "Create command pool");
    VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocate.commandPool = commandPool_;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = 1;
    checkVk(vkAllocateCommandBuffers(context_.device, &allocate, &command),
            "Allocate command buffer");

    VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    checkVk(vkCreateSemaphore(context_.device, &semaphore, nullptr, &acquired_),
            "Create acquire semaphore");
    VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    checkVk(vkCreateFence(context_.device, &fenceInfo, nullptr, &fence), "Create frame fence");
}

void FrameContext::destroy()
{
    picking.destroy(context_.allocator);
    profiler.destroy(context_.device);
    resources.destroy();
    vkDestroyFence(context_.device, fence, nullptr);
    vkDestroySemaphore(context_.device, acquired_, nullptr);
    vkDestroyCommandPool(context_.device, commandPool_, nullptr);
}

void FrameContext::wait() const
{
    checkVk(vkWaitForFences(context_.device, 1, &fence, VK_TRUE, UINT64_MAX), "Wait for frame");
}

bool FrameContext::ready() const
{
    const auto result = vkGetFenceStatus(context_.device, fence);
    if (result == VK_NOT_READY)
        return false;
    checkVk(result, "Poll frame fence");
    return true;
}

bool FrameContext::acquire(const VulkanSwapchain& swapchain)
{
    auto& profile = profiler.current;
    const double acquireStart = monotonicSeconds();
    VkResult result = vkAcquireNextImageKHR(context_.device, swapchain.handle, UINT64_MAX,
                                            acquired_, VK_NULL_HANDLE, &imageIndex);
    profile.acquireMs = (monotonicSeconds() - acquireStart) * 1000.0;
    if (result == VK_ERROR_OUT_OF_DATE_KHR)
        return false;
    suboptimal_ = result == VK_SUBOPTIMAL_KHR;
    if (!suboptimal_)
        checkVk(result, "Acquire swapchain image");
    return true;
}

void FrameContext::beginCommands() const
{
    checkVk(vkResetCommandBuffer(command, 0), "Reset command buffer");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    checkVk(vkBeginCommandBuffer(command, &begin), "Begin command buffer");
}

void FrameContext::endCommands() const
{
    checkVk(vkEndCommandBuffer(command), "End command buffer");
}

bool FrameContext::submitAndPresent(const VulkanSwapchain& swapchain)
{
    auto& profile = profiler.current;
    VkResult result;
    const double submitStart = monotonicSeconds();
    // Reset only after successful acquire, otherwise OUT_OF_DATE would leave an unsignaled fence.
    checkVk(vkResetFences(context_.device, 1, &fence), "Reset frame fence");
    VkSemaphoreSubmitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    wait.semaphore = acquired_;
    wait.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSemaphoreSubmitInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    signal.semaphore = swapchain.rendered[imageIndex];
    signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkCommandBufferSubmitInfo commands{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    commands.commandBuffer = command;
    VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    submit.waitSemaphoreInfoCount = 1;
    submit.pWaitSemaphoreInfos = &wait;
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &commands;
    submit.signalSemaphoreInfoCount = 1;
    submit.pSignalSemaphoreInfos = &signal;
    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &swapchain.rendered[imageIndex];
    present.swapchainCount = 1;
    present.pSwapchains = &swapchain.handle;
    present.pImageIndices = &imageIndex;
    {
        std::lock_guard lock(context_.queueMutex);
        checkVk(vkQueueSubmit2(context_.graphicsQueue, 1, &submit, fence), "Submit frame");
        const double presentStart = monotonicSeconds();
        profile.submitMs = (presentStart - submitStart) * 1000.0;
        result = vkQueuePresentKHR(context_.presentQueue, &present);
        profile.presentMs = (monotonicSeconds() - presentStart) * 1000.0;
    }
    if (result != VK_ERROR_OUT_OF_DATE_KHR && result != VK_SUBOPTIMAL_KHR)
        checkVk(result, "Present frame");
    return suboptimal_ || result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR;
}

FrameQueue::FrameQueue(VulkanContext& context, uint32_t count)
    : slots_{FrameContext(context), FrameContext(context)}, count_(count)
{
    if (count == 0 || count > slots_.size())
        throw std::invalid_argument("Expected one or two frames in flight");
}

void FrameQueue::initialize()
{
    for (auto& slot : slots())
        slot.initialize();
}

void FrameQueue::destroy()
{
    for (auto& slot : slots())
        slot.destroy();
}

void FrameQueue::waitAll()
{
    for (auto& slot : slots())
        if (slot.submission)
            slot.wait();
}

void FrameQueue::advance()
{
    current().submission = ++submitted_;
    current().profiler.current.submission = submitted_;
    index_ = (index_ + 1) % count_;
}
