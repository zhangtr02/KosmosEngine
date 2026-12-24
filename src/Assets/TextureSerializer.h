#pragma once

#include "TextureData.h"
#include <string>

namespace TextureSerializer
{
inline constexpr uint32_t version = 2;
inline constexpr size_t maxPixelBytes = 1ull << 30;
inline constexpr size_t headerBytes = 4 * sizeof(uint32_t);

std::string encode(const TextureData& texture);
TextureData decode(std::string bytes, TextureFormat expected, uint32_t maxDimension);
} // namespace TextureSerializer
