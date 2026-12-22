#include "VulkanContext.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

UploadCommands::~UploadCommands()
{
    vkDestroyFence(device, fence, nullptr);
    vkDestroyCommandPool(device, pool, nullptr);
}

uint32_t VulkanContext::findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags properties)
{
    VkPhysicalDeviceMemoryProperties memory;
    vkGetPhysicalDeviceMemoryProperties(physicalDevice, &memory);
    for (uint32_t i = 0; i < memory.memoryTypeCount; ++i)
        if ((typeBits & (1u << i)) &&
            (memory.memoryTypes[i].propertyFlags & properties) == properties)
            return i;
    throw std::runtime_error("No compatible memory type");
}

VulkanBuffer VulkanContext::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage,
                                         VkMemoryPropertyFlags properties)
{
    VulkanBuffer buffer;
    try
    {
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = size;
        info.usage = usage;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        checkVk(vkCreateBuffer(device, &info, nullptr, &buffer.handle), "Create buffer");
        VkMemoryRequirements requirements;
        vkGetBufferMemoryRequirements(device, buffer.handle, &requirements);
        VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocate.allocationSize = requirements.size;
        allocate.memoryTypeIndex = findMemoryType(requirements.memoryTypeBits, properties);
        checkVk(vkAllocateMemory(device, &allocate, nullptr, &buffer.memory),
                "Allocate buffer memory");
        checkVk(vkBindBufferMemory(device, buffer.handle, buffer.memory, 0), "Bind buffer memory");
        buffer.bytes = allocate.allocationSize;
    }
    catch (...)
    {
        destroyBuffer(buffer);
        throw;
    }
    return buffer;
}

VulkanBuffer VulkanContext::uploadBuffer(const void* data, VkDeviceSize size,
                                         VkBufferUsageFlags usage, const UploadCommands& upload)
{
    VulkanBuffer staging;
    VulkanBuffer destination;
    try
    {
        staging = createBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                               VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                   VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        void* mapped = nullptr;
        checkVk(vkMapMemory(device, staging.memory, 0, size, 0, &mapped), "Map staging memory");
        std::memcpy(mapped, data, static_cast<size_t>(size));
        vkUnmapMemory(device, staging.memory);
        destination = createBuffer(size, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

        beginUpload(upload.command);
        const VkBufferCopy region{0, 0, size};
        vkCmdCopyBuffer(upload.command, staging.handle, destination.handle, 1, &region);
        VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        if (usage & VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)
        {
            barrier.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                                   VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            barrier.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
        }
        else
        {
            barrier.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;
            barrier.dstAccessMask =
                VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT;
        }
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependency.memoryBarrierCount = 1;
        dependency.pMemoryBarriers = &barrier;
        vkCmdPipelineBarrier2(upload.command, &dependency);
        endUpload(upload.command, upload.fence);
    }
    catch (...)
    {
        destroyBuffer(staging);
        destroyBuffer(destination);
        throw;
    }
    destroyBuffer(staging);
    return destination;
}

void VulkanContext::destroyBuffer(VulkanBuffer& buffer)
{
    vkDestroyBuffer(device, buffer.handle, nullptr);
    vkFreeMemory(device, buffer.memory, nullptr);
    buffer = {};
}

void VulkanContext::beginUpload(VkCommandBuffer command)
{
    checkVk(vkResetCommandBuffer(command, 0), "Reset upload command buffer");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    checkVk(vkBeginCommandBuffer(command, &begin), "Begin upload");
}

void VulkanContext::endUpload(VkCommandBuffer commands, VkFence fence)
{
    checkVk(vkEndCommandBuffer(commands), "End upload");
    VkCommandBufferSubmitInfo command{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    command.commandBuffer = commands;
    VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &command;
    if (fence)
        checkVk(vkResetFences(device, 1, &fence), "Reset upload fence");
    {
        std::lock_guard lock(queueMutex);
        checkVk(vkQueueSubmit2(graphicsQueue, 1, &submit, fence), "Submit upload");
        if (!fence)
            checkVk(vkQueueWaitIdle(graphicsQueue), "Wait for startup upload");
    }
    if (fence)
        checkVk(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX), "Wait for upload fence");
}

VulkanImage VulkanContext::createImage(VkExtent2D extent, VkFormat format, VkImageUsageFlags usage,
                                       VkImageAspectFlags aspect, uint32_t mipLevels,
                                       VkSampleCountFlagBits samples, uint32_t layers, bool cube,
                                       uint32_t depth)
{
    VulkanImage image;
    image.format = format;
    try
    {
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.flags = cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
        info.imageType = depth > 1 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
        info.format = format;
        info.extent = {extent.width, extent.height, depth};
        info.mipLevels = mipLevels;
        info.arrayLayers = layers;
        info.samples = samples;
        info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = usage;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        checkVk(vkCreateImage(device, &info, nullptr, &image.handle), "Create image");
        VkMemoryRequirements requirements;
        vkGetImageMemoryRequirements(device, image.handle, &requirements);
        VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocate.allocationSize = requirements.size;
        allocate.memoryTypeIndex =
            findMemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        checkVk(vkAllocateMemory(device, &allocate, nullptr, &image.memory),
                "Allocate image memory");
        checkVk(vkBindImageMemory(device, image.handle, image.memory, 0), "Bind image memory");
        image.bytes = allocate.allocationSize;
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = image.handle;
        view.viewType = depth > 1    ? VK_IMAGE_VIEW_TYPE_3D
                        : cube       ? VK_IMAGE_VIEW_TYPE_CUBE
                        : layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY
                                     : VK_IMAGE_VIEW_TYPE_2D;
        view.format = format;
        view.subresourceRange = {aspect, 0, mipLevels, 0, info.arrayLayers};
        checkVk(vkCreateImageView(device, &view, nullptr, &image.view), "Create image view");
    }
    catch (...)
    {
        destroyImage(image);
        throw;
    }
    return image;
}

void VulkanContext::destroyImage(VulkanImage& image)
{
    vkDestroyImageView(device, image.view, nullptr);
    vkDestroyImage(device, image.handle, nullptr);
    vkFreeMemory(device, image.memory, nullptr);
    image = {};
}

VulkanImage VulkanContext::uploadImage(const void* pixels, VkExtent2D extent, VkFormat format,
                                       VkDeviceSize bytes, uint32_t mipLevels,
                                       VkCommandBuffer command, VkFence fence,
                                       std::span<const size_t> mipOffsets, uint32_t depth)
{
    VkPhysicalDeviceProperties deviceProperties;
    vkGetPhysicalDeviceProperties(physicalDevice, &deviceProperties);
    const auto& limits = deviceProperties.limits;
    const auto limit = depth > 1 ? limits.maxImageDimension3D : limits.maxImageDimension2D;
    if (!extent.width || !extent.height || !depth ||
        std::max({extent.width, extent.height, depth}) > limit)
        throw std::runtime_error("Texture dimensions exceed device limits");
    if (depth > 1 && mipLevels != 1)
        throw std::runtime_error("3D textures require a single mip level");
    VkFormatProperties properties;
    vkGetPhysicalDeviceFormatProperties(physicalDevice, format, &properties);
    VkFormatFeatureFlags required = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                    VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                                    VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    const uint32_t copiedLevels = std::max(1u, static_cast<uint32_t>(mipOffsets.size()));
    const bool needsBlits = copiedLevels < mipLevels;
    if (needsBlits)
        required |= VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT |
                    VK_FORMAT_FEATURE_BLIT_DST_BIT;
    if ((properties.optimalTilingFeatures & required) != required)
        throw std::runtime_error("Texture format lacks required Vulkan features");

    VulkanBuffer staging;
    VulkanImage image;
    try
    {
        staging = createBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                               VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                   VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        void* mapped = nullptr;
        checkVk(vkMapMemory(device, staging.memory, 0, bytes, 0, &mapped),
                "Map texture staging memory");
        std::memcpy(mapped, pixels, static_cast<size_t>(bytes));
        vkUnmapMemory(device, staging.memory);
        const VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                        VK_IMAGE_USAGE_SAMPLED_BIT |
                                        (needsBlits ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0);
        image = createImage(extent, format, usage, VK_IMAGE_ASPECT_COLOR_BIT, mipLevels,
                            VK_SAMPLE_COUNT_1_BIT, 1, false, depth);
        beginUpload(command);
        VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image.handle;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, copiedLevels, 0, 1};
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependency.imageMemoryBarrierCount = 1;
        dependency.pImageMemoryBarriers = &barrier;
        vkCmdPipelineBarrier2(command, &dependency);
        std::vector<VkBufferImageCopy> copies(copiedLevels);
        for (uint32_t level = 0; level < copiedLevels; ++level)
        {
            auto& copy = copies[level];
            copy.bufferOffset = mipOffsets.empty() ? 0 : mipOffsets[level];
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
            copy.imageExtent = {std::max(extent.width >> level, 1u),
                                std::max(extent.height >> level, 1u), depth};
        }
        vkCmdCopyBufferToImage(command, staging.handle, image.handle,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, copiedLevels, copies.data());
        generateMipmaps(image, extent, copiedLevels, mipLevels, command);
        endUpload(command, fence);
    }
    catch (...)
    {
        destroyBuffer(staging);
        destroyImage(image);
        throw;
    }
    destroyBuffer(staging);
    return image;
}

namespace
{
struct MipState
{
    VkImageLayout layout;
    VkPipelineStageFlags2 stage;
    VkAccessFlags2 access;
};

constexpr MipState discarded{VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_NONE, 0};
constexpr MipState target{VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT};
constexpr MipState source{VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_BLIT_BIT,
                          VK_ACCESS_2_TRANSFER_READ_BIT};
constexpr MipState sampled{VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                           VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                           VK_ACCESS_2_SHADER_SAMPLED_READ_BIT};

void transitionMips(VkCommandBuffer command, VkImage image, uint32_t first, uint32_t count,
                    MipState before, MipState after)
{
    if (!count)
        return;
    VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, first, count, 0, 1};
    barrier.oldLayout = before.layout;
    barrier.newLayout = after.layout;
    barrier.srcStageMask = before.stage;
    barrier.srcAccessMask = before.access;
    barrier.dstStageMask = after.stage;
    barrier.dstAccessMask = after.access;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(command, &dependency);
}
} // namespace

void VulkanContext::generateMipmaps(const VulkanImage& image, VkExtent2D extent,
                                    uint32_t copiedLevels, uint32_t mipLevels,
                                    VkCommandBuffer command)
{
    if (copiedLevels == mipLevels)
    {
        transitionMips(command, image.handle, 0, copiedLevels, target, sampled);
        return;
    }
    // Uploaded textures may already contain the first few mip levels.
    const uint32_t lastCopied = copiedLevels - 1;
    transitionMips(command, image.handle, 0, lastCopied, target, sampled);
    transitionMips(command, image.handle, lastCopied, 1, target, source);
    blitMipmaps(image, extent, lastCopied, mipLevels, command);
    transitionMips(command, image.handle, lastCopied, 1, source, sampled);
}

void VulkanContext::blitMipmaps(const VulkanImage& image, VkExtent2D extent, uint32_t sourceLevel,
                                uint32_t mipLevels, VkCommandBuffer command)
{
    const uint32_t first = sourceLevel + 1;
    if (first >= mipLevels)
        return;
    transitionMips(command, image.handle, first, mipLevels - first, discarded, target);

    int32_t width = static_cast<int32_t>(std::max(extent.width >> sourceLevel, 1u));
    int32_t height = static_cast<int32_t>(std::max(extent.height >> sourceLevel, 1u));
    for (uint32_t level = first; level < mipLevels; ++level)
    {
        if (level > first)
            transitionMips(command, image.handle, level - 1, 1, target, source);
        const int32_t nextWidth = std::max(width / 2, 1), nextHeight = std::max(height / 2, 1);
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, 1};
        blit.srcOffsets[1] = {width, height, 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
        blit.dstOffsets[1] = {nextWidth, nextHeight, 1};
        vkCmdBlitImage(command, image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image.handle,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
        width = nextWidth;
        height = nextHeight;
    }
    // The final mip was only written. All intermediate mips also served as blit sources.
    transitionMips(command, image.handle, first, mipLevels - 1 - first, source, sampled);
    transitionMips(command, image.handle, mipLevels - 1, 1, target, sampled);
}
