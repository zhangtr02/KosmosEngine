#pragma once

#include "VulkanContext.h"
#include <vector>

struct GLFWwindow;
class VulkanSwapchain
{
  public:
    explicit VulkanSwapchain(VulkanContext& context) : context_(context) {}
    bool recreate(GLFWwindow* window);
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
