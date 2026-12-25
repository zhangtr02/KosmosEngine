#pragma once

#include "Assets/Cache/CacheKey.h"
#include "Assets/ImportProgress.h"
#include "Assets/Model/ImportedModel.h"
#include "Renderer/Vulkan/VulkanContext.h"
#include <map>
#include <memory>

class TextureLoader;

// Models share immutable 2D images. Sampler state and descriptors are managed separately.
using TextureHandle = std::shared_ptr<const VulkanImage>;

class GpuTextureCache
{
  public:
    struct Stats
    {
        size_t images{}, references{};
        VkDeviceSize bytes{}, savedBytes{};
        // Cumulative work since renderer startup.
        size_t uploads{}, hits{};
        VkDeviceSize uploadedBytes{};
    };

    explicit GpuTextureCache(VulkanContext& context) : context_(context) {}
    std::vector<TextureHandle> upload(const UploadCommands& commands,
                                      std::span<const TextureSource> sources,
                                      std::span<const Material> materials, TextureLoader& loader,
                                      const ImportProgress& progress);
    void release(std::vector<TextureHandle>& handles);
    // After the frame fence and retired model descriptors. Only the renderer destroys images.
    Stats collectGarbage();

  private:
    struct Key
    {
        CacheKey::Hash content;
        VkFormat format;
        uint32_t width, height, mipLevels;
        auto operator<=>(const Key&) const = default;
    };
    using Images = std::map<Key, std::shared_ptr<VulkanImage>>;

    VulkanContext& context_;
    std::mutex mutex_;
    Images images_;
    bool dirty_ = false;
    Stats stats_;
};
