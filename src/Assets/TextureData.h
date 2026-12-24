#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

enum class TextureFormat
{
    Rgba8,
    Bc1,
    Bc3,
    Bc4,
    Bc5,
    Bc7
};

struct TextureData
{
    // Tightly packed mip chain. No offsets means a base image for GPU mip generation.
    static TextureData layout(TextureFormat format, uint32_t width, uint32_t height,
                              uint32_t levels, uint32_t maxDimension);
    size_t levelBytes(size_t level) const;
    uint32_t width{}, height{};
    std::shared_ptr<const uint8_t> data;
    size_t bytes{};
    std::vector<size_t> mipOffsets;
    TextureFormat format = TextureFormat::Rgba8;
};
