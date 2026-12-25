#include "VulkanAllocator.h"
#include "VulkanContext.h"

#define VMA_IMPLEMENTATION
#include <vk_mem_alloc.h>

void VulkanAllocator::initialize(VkInstance instance, VkPhysicalDevice physicalDevice,
                                 VkDevice device, bool memoryBudget)
{
    VmaAllocatorCreateInfo info{};
    info.instance = instance;
    info.physicalDevice = physicalDevice;
    info.device = device;
    info.vulkanApiVersion = VK_API_VERSION_1_3;
    // Limit idle space when small persistent frame resources outlive a large scene.
    info.preferredLargeHeapBlockSize = 32ull * 1024 * 1024;
    if (memoryBudget)
        info.flags = VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT;
    checkVk(vmaCreateAllocator(&info, &allocator_), "Create Vulkan memory allocator");
    vkGetPhysicalDeviceMemoryProperties(physicalDevice, &properties_);
    memoryBudget_ = memoryBudget;
}

void VulkanAllocator::destroy()
{
    vmaDestroyAllocator(allocator_);
    allocator_ = nullptr;
}

VulkanBuffer VulkanAllocator::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage,
                                           BufferMemory memory)
{
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VmaAllocationCreateInfo request{};
    if (memory == BufferMemory::Device)
        request.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    else
    {
        // Existing callers synchronize on fences and expect no explicit flush/invalidate.
        request.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
        request.requiredFlags =
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        request.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT |
                        (memory == BufferMemory::Readback
                             ? VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT
                             : VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
    }

    VulkanBuffer buffer;
    VmaAllocationInfo allocation{};
    checkVk(vmaCreateBuffer(allocator_, &info, &request, &buffer.handle, &buffer.allocation,
                            &allocation),
            "Allocate buffer");
    buffer.bytes = allocation.size;
    buffer.mapped = allocation.pMappedData;
    return buffer;
}

void VulkanAllocator::destroyBuffer(VulkanBuffer& buffer)
{
    vmaDestroyBuffer(allocator_, buffer.handle, buffer.allocation);
    buffer = {};
}

VulkanImage VulkanAllocator::createImage(const VkImageCreateInfo& info)
{
    VulkanImage image;
    VmaAllocationCreateInfo request{};
    request.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VmaAllocationInfo allocation{};
    checkVk(
        vmaCreateImage(allocator_, &info, &request, &image.handle, &image.allocation, &allocation),
        "Allocate image");
    image.bytes = allocation.size;
    image.format = info.format;
    return image;
}

void VulkanAllocator::destroyImage(VulkanImage& image)
{
    vmaDestroyImage(allocator_, image.handle, image.allocation);
    image = {};
}

VulkanAllocator::Stats VulkanAllocator::stats()
{
    // Refresh the driver's estimate periodically. VMA's allocation counters are live.
    if (memoryBudget_ && frame_++ % 60 == 0)
        vmaSetCurrentFrameIndex(allocator_, frame_);
    VmaBudget heaps[VK_MAX_MEMORY_HEAPS]{};
    vmaGetHeapBudgets(allocator_, heaps);
    Stats result;
    for (uint32_t i = 0; i < properties_.memoryHeapCount; ++i)
    {
        const auto& heap = heaps[i];
        result.used += heap.statistics.allocationBytes;
        result.reserved += heap.statistics.blockBytes;
        result.allocations += heap.statistics.allocationCount;
        result.blocks += heap.statistics.blockCount;
        if (memoryBudget_ && (properties_.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT))
        {
            result.deviceUsage += heap.usage;
            result.budget += heap.budget;
        }
    }
    return result;
}
