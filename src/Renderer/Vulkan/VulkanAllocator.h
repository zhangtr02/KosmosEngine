#pragma once

#include "Renderer/Profiling/FrameProfile.h"
#include <vulkan/vulkan.h>

struct VmaAllocator_T;
struct VmaAllocation_T;

enum class BufferMemory
{
    Device,
    Upload,
    Readback
};

struct VulkanBuffer
{
    VkBuffer handle{};
    void* mapped{}; // Persistently mapped for coherent upload and readback buffers.
    VmaAllocation_T* allocation{};
    VkDeviceSize bytes{};
};
struct VulkanImage
{
    VkImage handle{};
    VmaAllocation_T* allocation{};
    VkImageView view{};
    VkFormat format{};
    VkDeviceSize bytes{};
};

class VulkanAllocator
{
  public:
    void initialize(VkInstance instance, VkPhysicalDevice physicalDevice, VkDevice device,
                    bool memoryBudget);
    void destroy();
    VulkanBuffer createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, BufferMemory memory);
    void destroyBuffer(VulkanBuffer& buffer);
    VulkanImage createImage(const VkImageCreateInfo& info);
    void destroyImage(VulkanImage& image);
    MemoryStats stats();

  private:
    VmaAllocator_T* allocator_{};
    VkPhysicalDeviceMemoryProperties properties_{};
    bool memoryBudget_{};
    uint32_t frame_{};
};
