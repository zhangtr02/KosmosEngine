#pragma once
#include "Assets/TextureData.h"
#include <span>

class JobSystem;
struct TextureBuildSettings;

TextureData compressTexture(const TextureData& rgba, const TextureBuildSettings& settings,
                            JobSystem& jobs);
// Returns RGBA for source mip chains or channel layouts that need CPU processing.
TextureData transcodeBasis(std::span<const uint8_t> encoded, TextureFormat target,
                           uint32_t maxDimension);
