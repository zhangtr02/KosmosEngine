#pragma once

#include "TextureData.h"
#include <optional>
#include <string>

namespace TextureSerializer
{
inline constexpr uint32_t version = 2;
inline constexpr size_t maxPixelBytes = 1ull << 30;
inline constexpr size_t headerBytes = 4 * sizeof(uint32_t);

std::string encode(const TextureData& texture);
// Cache entries must match the requested BC format and contain a full mip chain.
// Cooked native DDS payloads may have a shorter chain.
TextureData decode(std::string bytes, uint32_t maxDimension,
                   std::optional<TextureFormat> expected = {});
} // namespace TextureSerializer
