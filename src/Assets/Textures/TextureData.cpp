#include "TextureData.h"
#include <algorithm>
#include <bit>
#include <limits>
#include <stdexcept>

TextureData TextureData::layout(TextureFormat format, uint32_t width, uint32_t height,
                                uint32_t levels, uint32_t maxDimension)
{
    if (!width || !height || width > maxDimension || height > maxDimension || !levels ||
        levels > static_cast<uint32_t>(std::bit_width(std::max(width, height))))
        throw std::runtime_error("Invalid texture dimensions or mip count");

    TextureData result{width, height, {}, 0, {}, format};
    for (uint32_t i = 0; i < levels; ++i)
    {
        // BC textures still take one complete 4x4 block at the tail of the chain.
        uint64_t w = std::max(1u, width >> i), h = std::max(1u, height >> i);
        if (format != TextureFormat::Rgba8)
        {
            w = (w + 3) / 4;
            h = (h + 3) / 4;
        }
        const size_t unit =
            format == TextureFormat::Rgba8
                ? 4
                : (format == TextureFormat::Bc1 || format == TextureFormat::Bc4 ? 8 : 16);
        if (w * h > UINT32_MAX ||
            w * h > (std::numeric_limits<size_t>::max() - result.bytes) / unit)
            throw std::runtime_error("Texture is too large");
        result.mipOffsets.push_back(result.bytes);
        result.bytes += static_cast<size_t>(w * h) * unit;
    }
    return result;
}

size_t TextureData::levelBytes(size_t level) const
{
    return (level + 1 < mipOffsets.size() ? mipOffsets[level + 1] : bytes) - mipOffsets[level];
}
