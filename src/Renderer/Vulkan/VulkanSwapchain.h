#pragma once

#include "VulkanContext.h"
#include <vector>

class VulkanSwapchain
{
  public:
    VulkanSwapchain(VulkanContext& context, bool vsync) : context_(context), vsync_(vsync) {}
    void recreate(VkExtent2D framebufferSize);
    void destroy();
    bool vsync() const { return presentMode_ == VK_PRESENT_MODE_FIFO_KHR; }

    VkSwapchainKHR handle{};
    VkFormat format{};
    VkExtent2D extent{};
    std::vector<VkImage> images;
    std::vector<VkImageView> views;
    // Presentation semaphores belong to images, not frames in flight.
    std::vector<VkSemaphore> rendered;

  private:
    VulkanContext& context_;
    bool vsync_;
    VkPresentModeKHR presentMode_ = VK_PRESENT_MODE_FIFO_KHR;
};
