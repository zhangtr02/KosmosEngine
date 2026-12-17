#include "Renderer.h"
#include <GLFW/glfw3.h>
#include <algorithm>

void Renderer::createSwapchain()
{
    int width, height;
    glfwGetFramebufferSize(window_, &width, &height);
    while (width == 0 || height == 0 || glfwGetWindowAttrib(window_, GLFW_ICONIFIED))
    {
        if (glfwWindowShouldClose(window_))
            return;
        glfwWaitEvents();
        glfwGetFramebufferSize(window_, &width, &height);
    }
    // Recreation waits for all queues; ordinary frames use a fence.
    {
        auto lock = lockQueues();
        checkVk(vkDeviceWaitIdle(context_.device), "Wait before swapchain recreation");
    }
    destroySwapchain();
    VkSurfaceCapabilitiesKHR capabilities;
    checkVk(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(context_.physicalDevice, context_.surface,
                                                      &capabilities),
            "Query surface capabilities");
    if (!(capabilities.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))
        throw std::runtime_error("Surface does not support color attachments");
    uint32_t count = 0;
    checkVk(vkGetPhysicalDeviceSurfaceFormatsKHR(context_.physicalDevice, context_.surface, &count,
                                                 nullptr),
            "Query surface formats");
    std::vector<VkSurfaceFormatKHR> formats(count);
    checkVk(vkGetPhysicalDeviceSurfaceFormatsKHR(context_.physicalDevice, context_.surface, &count,
                                                 formats.data()),
            "Query surface formats");
    if (formats.empty())
        throw std::runtime_error("Surface has no supported format");
    auto selected = formats.front();
    for (auto format : formats)
        if ((format.format == VK_FORMAT_B8G8R8A8_SRGB ||
             format.format == VK_FORMAT_R8G8B8A8_SRGB) &&
            format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
        {
            selected = format;
            if (format.format == VK_FORMAT_B8G8R8A8_SRGB)
                break;
        }
    if (selected.format == VK_FORMAT_UNDEFINED)
        selected.format = VK_FORMAT_B8G8R8A8_SRGB;
    if ((selected.format != VK_FORMAT_B8G8R8A8_SRGB &&
         selected.format != VK_FORMAT_R8G8B8A8_SRGB) ||
        selected.colorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
        throw std::runtime_error("An sRGB swapchain format is required");
    const bool formatChanged = format_ != selected.format;
    format_ = selected.format;
    extent_ = capabilities.currentExtent;
    if (extent_.width == UINT32_MAX)
    {
        extent_.width = std::clamp(static_cast<uint32_t>(width), capabilities.minImageExtent.width,
                                   capabilities.maxImageExtent.width);
        extent_.height =
            std::clamp(static_cast<uint32_t>(height), capabilities.minImageExtent.height,
                       capabilities.maxImageExtent.height);
    }
    uint32_t imageCount = capabilities.minImageCount + 1;
    if (capabilities.maxImageCount)
        imageCount = std::min(imageCount, capabilities.maxImageCount);
    VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    info.surface = context_.surface;
    info.minImageCount = imageCount;
    info.imageFormat = format_;
    info.imageColorSpace = selected.colorSpace;
    info.imageExtent = extent_;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    const std::array families{context_.graphicsFamily, context_.presentFamily};
    info.imageSharingMode = context_.graphicsFamily == context_.presentFamily
                                ? VK_SHARING_MODE_EXCLUSIVE
                                : VK_SHARING_MODE_CONCURRENT;
    if (info.imageSharingMode == VK_SHARING_MODE_CONCURRENT)
    {
        info.queueFamilyIndexCount = 2;
        info.pQueueFamilyIndices = families.data();
    }
    info.preTransform = capabilities.currentTransform;
    for (auto alpha :
         {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
          VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR})
        if (capabilities.supportedCompositeAlpha & alpha)
        {
            info.compositeAlpha = alpha;
            break;
        }
    info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    info.clipped = VK_TRUE;
    checkVk(vkCreateSwapchainKHR(context_.device, &info, nullptr, &swapchain_), "Create swapchain");
    checkVk(vkGetSwapchainImagesKHR(context_.device, swapchain_, &count, nullptr),
            "Get swapchain images");
    images_.resize(count);
    checkVk(vkGetSwapchainImagesKHR(context_.device, swapchain_, &count, images_.data()),
            "Get swapchain images");
    views_.resize(count);
    rendered_.resize(count);
    for (uint32_t i = 0; i < count; ++i)
    {
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = images_[i];
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = format_;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        checkVk(vkCreateImageView(context_.device, &view, nullptr, &views_[i]),
                "Create image view");
        VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        checkVk(vkCreateSemaphore(context_.device, &semaphore, nullptr, &rendered_[i]),
                "Create present semaphore");
    }
    if (!postprocessPipeline_ || formatChanged)
    {
        vkDestroyPipeline(context_.device, postprocessPipeline_, nullptr);
        postprocessPipeline_ = VK_NULL_HANDLE;
        createPipeline(PipelineType::Postprocess);
    }
    resized_ = false;
}

void Renderer::destroySwapchain()
{
    destroyRenderTargets();
    for (auto semaphore : rendered_)
        vkDestroySemaphore(context_.device, semaphore, nullptr);
    for (auto view : views_)
        vkDestroyImageView(context_.device, view, nullptr);
    rendered_.clear();
    views_.clear();
    images_.clear();
    vkDestroySwapchainKHR(context_.device, swapchain_, nullptr);
    swapchain_ = VK_NULL_HANDLE;
}
