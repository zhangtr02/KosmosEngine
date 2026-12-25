#pragma once

#include "VulkanContext.h"
#include <vector>

class VulkanSwapchain
{
  public:
    explicit VulkanSwapchain(VulkanContext& context) : context_(context) {}
    void recreate(VkExtent2D framebufferSize);
    void destroy();

    VkSwapchainKHR handle{};
    VkFormat format{};
    VkExtent2D extent{};
    std::vector<VkImage> images;
    std::vector<VkImageView> views;
    // Presentation semaphores belong to images, not frames in flight.
    std::vector<VkSemaphore> rendered;

  private:
    VulkanContext& context_;
};
