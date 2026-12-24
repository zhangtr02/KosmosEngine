#pragma once

#include "VulkanContext.h"

// Borrows the caller's command buffer and fence. Only flush() submits work.
// Images belong to the caller and become ready after the final flush.
class TextureUploadBatch
{
  public:
    TextureUploadBatch(VulkanContext& context, VkCommandBuffer command, VkFence fence,
                       VkDeviceSize capacity);
    ~TextureUploadBatch();
    TextureUploadBatch(const TextureUploadBatch&) = delete;
    TextureUploadBatch& operator=(const TextureUploadBatch&) = delete;

    VulkanImage upload(const void* pixels, VkExtent2D extent, VkFormat format, VkDeviceSize bytes,
                       uint32_t mipLevels, std::span<const size_t> mipOffsets = {},
                       uint32_t depth = 1);
    void flush();

  private:
    VkDeviceSize stage(const void* pixels, VkDeviceSize bytes);
    void releaseStaging();

    VulkanContext& context_;
    VkCommandBuffer command_;
    VkFence fence_;
    VkDeviceSize capacity_;
    VulkanBuffer staging_;
    void* mapped_ = nullptr;
    VkDeviceSize used_ = 0;
};
