#include "TextureSerializer.h"
#include "Core/BinaryArchive.h"
#include <algorithm>
#include <bit>

std::string TextureSerializer::encode(const TextureData& texture)
{
    std::string bytes;
    BinaryWriter writer(bytes);
    const auto levels = static_cast<uint32_t>(texture.mipOffsets.size());
    writer.reserve(headerBytes + texture.bytes);
    const auto format = static_cast<uint32_t>(texture.format);
    writer(texture.width, texture.height, levels, format);
    writer.append(texture.data.get(), texture.bytes);
    return bytes;
}

TextureData TextureSerializer::decode(std::string bytes, uint32_t maxDimension,
                                      std::optional<TextureFormat> expected)
{
    // The pixels share the record allocation until the staging copy completes.
    auto storage = std::make_shared<std::string>(std::move(bytes));
    BinaryReader reader(*storage);
    uint32_t width{}, height{}, levels{}, format{};
    reader(width, height, levels, format);
    const auto type = static_cast<TextureFormat>(format);
    if (format > static_cast<uint32_t>(TextureFormat::Bc7) ||
        (expected && (type != *expected ||
                      levels != static_cast<uint32_t>(std::bit_width(std::max(width, height))))) ||
        (type == TextureFormat::Rgba8 && levels > 1))
        throw std::runtime_error("Invalid cached texture format or mip count");
    auto texture = TextureData::layout(type, width, height,
                                       type == TextureFormat::Rgba8 ? 1 : levels, maxDimension);
    if (type == TextureFormat::Rgba8)
        texture.mipOffsets.clear();
    const auto pixels = reader.take(texture.bytes);
    if (!reader.finished())
        throw std::runtime_error("Invalid cached texture size");
    texture.data = {storage, reinterpret_cast<const uint8_t*>(pixels.data())};
    return texture;
}
