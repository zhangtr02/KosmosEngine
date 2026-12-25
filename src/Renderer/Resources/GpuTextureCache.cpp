#include "GpuTextureCache.h"
#include "Assets/Processing/TextureLoader.h"
#include "Renderer/Vulkan/TextureUploadBatch.h"
#include <algorithm>
#include <bit>

namespace
{
VkFormat imageFormat(TextureFormat format, bool srgb)
{
    switch (format)
    {
    case TextureFormat::Bc1:
        return srgb ? VK_FORMAT_BC1_RGBA_SRGB_BLOCK : VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
    case TextureFormat::Bc3:
        return srgb ? VK_FORMAT_BC3_SRGB_BLOCK : VK_FORMAT_BC3_UNORM_BLOCK;
    case TextureFormat::Bc4:
        return VK_FORMAT_BC4_UNORM_BLOCK;
    case TextureFormat::Bc5:
        return VK_FORMAT_BC5_UNORM_BLOCK;
    case TextureFormat::Bc7:
        return srgb ? VK_FORMAT_BC7_SRGB_BLOCK : VK_FORMAT_BC7_UNORM_BLOCK;
    case TextureFormat::Rgba8:
        return srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    }
    throw std::runtime_error("Unsupported material texture format");
}

std::span<const uint8_t> imagePixels(const TextureSource& source, const TextureData& texture)
{
    if (source.hasImage())
        return {texture.data.get(), texture.bytes};
    static constexpr std::array<uint8_t, 4> normal{128, 128, 255, 255}, white{255, 255, 255, 255};
    return source.flatNormal ? normal : white;
}
} // namespace

std::vector<TextureHandle> GpuTextureCache::upload(const UploadCommands& commands,
                                                   std::span<const TextureSource> sources,
                                                   std::span<const Material> materials,
                                                   TextureLoader& loader,
                                                   const ImportProgress& progress)
{
    if (sources.empty())
        return {};
    if (!context_.bcTextures && std::ranges::any_of(sources,
                                                    [](const auto& source)
                                                    {
                                                        return source.encoding ==
                                                               TextureEncoding::Dds;
                                                    }))
        throw std::runtime_error("DDS textures require Vulkan BC texture support");

    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(context_.physicalDevice, &properties);
    const bool fallbackOnly = std::ranges::none_of(sources, &TextureSource::hasImage);
    TextureUploadBatch batch(context_, commands.command, commands.fence,
                             fallbackOnly ? 4096 : 16 * 1024 * 1024);
    std::vector<TextureHandle> handles(sources.size());
    Images pending;
    VkDeviceSize uploadedBytes = 0;
    // Hash each decoded image in parallel with earlier uploads. The loader publishes
    // each slot before the ordered consumer reads it.
    std::vector<Key> keys(sources.size());
    const auto prepare = [&](size_t index, const TextureData& texture)
    {
        const auto& source = sources[index];
        const auto pixels = imagePixels(source, texture);
        const VkExtent2D extent =
            source.hasImage() ? VkExtent2D{texture.width, texture.height} : VkExtent2D{1, 1};
        const auto format = imageFormat(texture.format, source.srgb);
        const uint32_t levels = texture.format == TextureFormat::Rgba8
                                    ? std::bit_width(std::max(extent.width, extent.height))
                                    : static_cast<uint32_t>(texture.mipOffsets.size());
        // The cooked payload alone doesn't distinguish sRGB from linear sampling.
        const CacheKey hash("GpuTexture",
                            {std::as_bytes(pixels), std::as_bytes(std::span(texture.mipOffsets))});
        keys[index] = {hash.hash, format, extent.width, extent.height, levels};
    };
    const auto consume = [&](size_t index, const TextureData& texture)
    {
        const auto& key = keys[index];
        auto& handle = handles[index];
        {
            std::lock_guard lock(mutex_);
            if (auto it = images_.find(key); it != images_.end())
            {
                handle = it->second;
                return;
            }
        }

        // Keep this upload's new images private until the last transfer has completed.
        auto [it, inserted] = pending.try_emplace(key);
        if (inserted)
        {
            it->second = std::make_shared<VulkanImage>();
            const auto pixels = imagePixels(sources[index], texture);
            *it->second = batch.upload(pixels.data(), {key.width, key.height}, key.format,
                                       pixels.size(), key.mipLevels, texture.mipOffsets);
            uploadedBytes += pixels.size();
        }
        handle = it->second;
    };

    try
    {
        loader.load(sources, materials, context_.bcTextures, properties.limits.maxImageDimension2D,
                    progress, consume, prepare);
        batch.flush();
        std::lock_guard lock(mutex_);
        const auto uploads = pending.size();
        images_.merge(pending);
        if (!pending.empty())
            throw std::logic_error("Concurrent uploads of the same texture");
        stats_.uploads += uploads;
        stats_.hits += handles.size() - uploads;
        stats_.uploadedBytes += uploadedBytes;
        dirty_ = true;
    }
    catch (...)
    {
        for (auto& [key, image] : pending)
            if (image)
                context_.destroyImage(*image);
        release(handles);
        throw;
    }
    return handles;
}

void GpuTextureCache::release(std::vector<TextureHandle>& handles)
{
    std::lock_guard lock(mutex_);
    handles.clear();
    dirty_ = true;
}

GpuTextureCache::Stats GpuTextureCache::collectGarbage()
{
    std::lock_guard lock(mutex_);
    if (!dirty_)
        return stats_;

    stats_.references = 0;
    stats_.bytes = stats_.savedBytes = 0;
    std::erase_if(images_,
                  [&](const auto& entry)
                  {
                      const auto& image = entry.second;
                      // A lookup takes the same lock. The cache owns the last reference until here.
                      const auto references = image.use_count() - 1;
                      if (!references)
                      {
                          context_.destroyImage(*image);
                          return true;
                      }
                      stats_.references += references;
                      stats_.bytes += image->bytes;
                      stats_.savedBytes += image->bytes * (references - 1);
                      return false;
                  });
    stats_.images = images_.size();
    dirty_ = false;
    return stats_;
}
