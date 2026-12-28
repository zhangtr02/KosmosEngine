#include "VulkanSwapchain.h"
#include <algorithm>
#include <array>

void VulkanSwapchain::recreate(VkExtent2D framebufferSize)
{
    // Recreation waits for all queues; ordinary frames use a fence.
    {
        std::lock_guard lock(context_.queueMutex);
        checkVk(vkDeviceWaitIdle(context_.device), "Wait before swapchain recreation");
    }
    destroy();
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
    for (auto candidate : formats)
        if ((candidate.format == VK_FORMAT_B8G8R8A8_SRGB ||
             candidate.format == VK_FORMAT_R8G8B8A8_SRGB) &&
            candidate.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
        {
            selected = candidate;
            if (candidate.format == VK_FORMAT_B8G8R8A8_SRGB)
                break;
        }
    if (selected.format == VK_FORMAT_UNDEFINED)
        selected.format = VK_FORMAT_B8G8R8A8_SRGB;
    if ((selected.format != VK_FORMAT_B8G8R8A8_SRGB &&
         selected.format != VK_FORMAT_R8G8B8A8_SRGB) ||
        selected.colorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
        throw std::runtime_error("An sRGB swapchain format is required");
    format = selected.format;
    extent = capabilities.currentExtent;
    if (extent.width == UINT32_MAX)
    {
        extent.width = std::clamp(framebufferSize.width, capabilities.minImageExtent.width,
                                  capabilities.maxImageExtent.width);
        extent.height = std::clamp(framebufferSize.height, capabilities.minImageExtent.height,
                                   capabilities.maxImageExtent.height);
    }
    uint32_t imageCount = capabilities.minImageCount + 1;
    if (capabilities.maxImageCount)
        imageCount = std::min(imageCount, capabilities.maxImageCount);
    VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    info.surface = context_.surface;
    info.minImageCount = imageCount;
    info.imageFormat = format;
    info.imageColorSpace = selected.colorSpace;
    info.imageExtent = extent;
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
    if (!vsync_)
    {
        const auto query = [&](VkPresentModeKHR* modes)
        {
            checkVk(vkGetPhysicalDeviceSurfacePresentModesKHR(context_.physicalDevice,
                                                              context_.surface, &count, modes),
                    "Query present modes");
        };
        query(nullptr);
        std::vector<VkPresentModeKHR> modes(count);
        query(modes.data());
        if (std::ranges::find(modes, VK_PRESENT_MODE_IMMEDIATE_KHR) != modes.end())
            info.presentMode = VK_PRESENT_MODE_IMMEDIATE_KHR;
    }
    info.clipped = VK_TRUE;
    checkVk(vkCreateSwapchainKHR(context_.device, &info, nullptr, &handle), "Create swapchain");
    presentMode_ = info.presentMode;
    checkVk(vkGetSwapchainImagesKHR(context_.device, handle, &count, nullptr),
            "Get swapchain images");
    images.resize(count);
    checkVk(vkGetSwapchainImagesKHR(context_.device, handle, &count, images.data()),
            "Get swapchain images");
    views.resize(count);
    rendered.resize(count);
    for (uint32_t i = 0; i < count; ++i)
    {
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = images[i];
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = format;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        checkVk(vkCreateImageView(context_.device, &view, nullptr, &views[i]), "Create image view");
        VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        checkVk(vkCreateSemaphore(context_.device, &semaphore, nullptr, &rendered[i]),
                "Create present semaphore");
    }
}

void VulkanSwapchain::destroy()
{
    for (auto semaphore : rendered)
        vkDestroySemaphore(context_.device, semaphore, nullptr);
    for (auto view : views)
        vkDestroyImageView(context_.device, view, nullptr);
    rendered.clear();
    views.clear();
    images.clear();
    vkDestroySwapchainKHR(context_.device, handle, nullptr);
    handle = VK_NULL_HANDLE;
}
