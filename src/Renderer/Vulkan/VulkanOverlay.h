#pragma once

#include <functional>
#include <mutex>
#include <vulkan/vulkan.h>

// Optional editor integration. The backend unregisters its callback before shutdown.
struct VulkanOverlay
{
    std::mutex& queueMutex;
    VkInstance instance{};
    VkPhysicalDevice physicalDevice{};
    VkDevice device{};
    uint32_t queueFamily{};
    VkQueue queue{};
    VkFormat format{};
    uint32_t imageCount{};
    std::function<void(VkCommandBuffer)> draw;
};
