#include "TextureCache.h"
#include "Assets/Textures/TextureSource.h"
#include "Assets/Textures/TextureDecoder.h"
#include "Assets/Textures/TextureSerializer.h"
#include <bit>
#include <iostream>

namespace
{
CacheKey textureKey(const TextureSource& source, const TextureBuildSettings& settings)
{
    // Bump when the Basis encoder, quality preset or mip filter changes.
    constexpr uint32_t buildVersion = 2;
    const uint32_t recipe[] = {buildVersion,
                               TextureSerializer::version,
                               static_cast<uint32_t>(source.encoding),
                               source.extent.x,
                               source.extent.y,
                               static_cast<uint32_t>(settings.usage),
                               static_cast<uint32_t>(settings.format),
                               std::bit_cast<uint32_t>(settings.alphaCutoff)};
    const auto& image = source.embedded;
    return {
        "Textures",
        {std::as_bytes(std::span(recipe)), std::as_bytes(std::span(image.data.get(), image.size))}};
}
} // namespace

TextureCache::Result TextureCache::load(const TextureSource& source,
                                        const TextureBuildSettings& settings, uint32_t maxDimension,
                                        JobSystem& jobs) const
{
    if (!source.hasImage())
        return {{}, Status::Bypass};
    // Native DDS and devices without BC support need no derived disk copy.
    if (source.encoding == TextureEncoding::Dds || settings.format == TextureFormat::Rgba8)
        return {decodeTexture(source, maxDimension), Status::Bypass};

    // Hash and decode the same snapshot, even if an external file changes during import.
    auto snapshot = source;
    if (!snapshot.embedded.data)
        snapshot.embedded = readEncodedImage(source.path);
    const auto key = textureKey(snapshot, settings);
    // A second view of the same image rechecks the cache after the first publishes it.
    std::lock_guard lock(locks_[key.hash[0] % locks_.size()]);
    try
    {
        if (auto bytes =
                cache_.read(key, TextureSerializer::maxPixelBytes + TextureSerializer::headerBytes))
            return {TextureSerializer::decode(std::move(*bytes), maxDimension, settings.format),
                    Status::Hit};
    }
    catch (const std::exception& error)
    {
        std::clog << "Texture cache read skipped: " << error.what() << '\n';
    }

    auto texture = buildTexture(snapshot, settings, maxDimension, jobs);
    if (texture.bytes > TextureSerializer::maxPixelBytes)
        return {std::move(texture), Status::Bypass};
    try
    {
        if (cache_.write(key, TextureSerializer::encode(texture)))
            return {std::move(texture), Status::Miss};
    }
    catch (const std::exception& error)
    {
        std::clog << "Texture cache write skipped: " << error.what() << '\n';
    }
    return {std::move(texture), Status::WriteFailed};
}
