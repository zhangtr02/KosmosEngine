#include "TextureUploadBatch.h"
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <vector>

TextureUploadBatch::TextureUploadBatch(VulkanContext& context, VkCommandBuffer command,
                                       VkFence fence, VkDeviceSize capacity)
    : context_(context), command_(command), fence_(fence), capacity_(capacity)
{
}

TextureUploadBatch::~TextureUploadBatch()
{
    // An aborted upload discards unsubmitted commands with the model's pool.
    releaseStaging();
}

void TextureUploadBatch::releaseStaging()
{
    if (mapped_)
        vkUnmapMemory(context_.device, staging_.memory);
    mapped_ = nullptr;
    context_.destroyBuffer(staging_);
}

void TextureUploadBatch::flush()
{
    if (!used_)
        return;
    // endUpload waits for completion before we reuse either the buffer or the commands.
    context_.endUpload(command_, fence_);
    used_ = 0;
}

VkDeviceSize TextureUploadBatch::stage(const void* pixels, VkDeviceSize bytes)
{
    // All supported texel and BC block sizes divide 16. The mip offsets are
    // already aligned within each payload.
    constexpr VkDeviceSize alignment = 16;
    auto offset = (used_ + alignment - 1) & ~(alignment - 1);
    if (offset > capacity_ || bytes > capacity_ - offset)
    {
        flush();
        offset = 0;
    }
    if (bytes > capacity_)
    {
        releaseStaging();
        capacity_ = bytes;
    }
    if (!mapped_)
    {
        staging_ = context_.createBuffer(capacity_, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                             VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        checkVk(vkMapMemory(context_.device, staging_.memory, 0, capacity_, 0, &mapped_),
                "Map texture staging memory");
    }
    if (!used_)
        context_.beginUpload(command_);
    std::memcpy(static_cast<std::byte*>(mapped_) + offset, pixels, static_cast<size_t>(bytes));
    used_ = offset + bytes;
    return offset;
}

VulkanImage TextureUploadBatch::upload(const void* pixels, VkExtent2D extent, VkFormat format,
                                       VkDeviceSize bytes, uint32_t mipLevels,
                                       std::span<const size_t> mipOffsets, uint32_t depth)
{
    VkPhysicalDeviceProperties deviceProperties;
    vkGetPhysicalDeviceProperties(context_.physicalDevice, &deviceProperties);
    const auto& limits = deviceProperties.limits;
    const auto limit = depth > 1 ? limits.maxImageDimension3D : limits.maxImageDimension2D;
    if (!extent.width || !extent.height || !depth ||
        std::max({extent.width, extent.height, depth}) > limit)
        throw std::runtime_error("Texture dimensions exceed device limits");
    if (depth > 1 && mipLevels != 1)
        throw std::runtime_error("3D textures require a single mip level");
    VkFormatProperties properties;
    vkGetPhysicalDeviceFormatProperties(context_.physicalDevice, format, &properties);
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

    const auto offset = stage(pixels, bytes);
    VulkanImage image;
    try
    {
        const VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                        VK_IMAGE_USAGE_SAMPLED_BIT |
                                        (needsBlits ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0);
        image = context_.createImage(extent, format, usage, VK_IMAGE_ASPECT_COLOR_BIT, mipLevels,
                                     VK_SAMPLE_COUNT_1_BIT, 1, false, depth);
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
        vkCmdPipelineBarrier2(command_, &dependency);
        std::vector<VkBufferImageCopy> copies(copiedLevels);
        for (uint32_t level = 0; level < copiedLevels; ++level)
        {
            auto& copy = copies[level];
            copy.bufferOffset = offset + (mipOffsets.empty() ? 0 : mipOffsets[level]);
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
            copy.imageExtent = {std::max(extent.width >> level, 1u),
                                std::max(extent.height >> level, 1u), depth};
        }
        vkCmdCopyBufferToImage(command_, staging_.handle, image.handle,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, copiedLevels, copies.data());
        context_.generateMipmaps(image, extent, copiedLevels, mipLevels, command_);
    }
    catch (...)
    {
        context_.destroyImage(image);
        throw;
    }
    return image;
}
