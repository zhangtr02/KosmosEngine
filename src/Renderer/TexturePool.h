#pragma once

#include "Vulkan/VulkanContext.h"
#include <vector>

// Frame-local 2D render targets have one mip and one layer.
struct TextureDesc
{
    VkExtent2D extent;
    VkFormat format;
    VkImageUsageFlags usage;
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;

    bool operator==(const TextureDesc& other) const
    {
        return extent.width == other.extent.width && extent.height == other.extent.height &&
               format == other.format && usage == other.usage && aspect == other.aspect &&
               samples == other.samples;
    }
};

class TexturePool
{
  public:
    explicit TexturePool(VulkanContext& context) : context_(context) {}
    TexturePool(const TexturePool&) = delete;
    TexturePool& operator=(const TexturePool&) = delete;

    // Called after the previous frame's fence. Slots stay valid until the next frame.
    void beginFrame();
    uint32_t acquire(const TextureDesc& desc);
    void release(uint32_t slot) { entries_[slot].inUse = false; }
    const VulkanImage& image(uint32_t slot) const { return entries_.at(slot).image; }
    size_t size() const { return entries_.size(); }
    void clear();

    struct Stats
    {
        uint32_t logical{}, physical{}, created{};
        VkDeviceSize bytes{}; // Includes idle images.
    };
    const Stats& stats() const { return stats_; }

  private:
    struct Entry
    {
        TextureDesc desc;
        VulkanImage image;
        VkDeviceSize bytes{};
        uint64_t lastFrame{};
        bool inUse{};
    };
    VulkanContext& context_;
    std::vector<Entry> entries_;
    uint64_t frame_{};
    Stats stats_;
};
