#pragma once
#include "Assets/TextureData.h"
#include <span>

class JobSystem;
struct TextureSource;
struct Material;

enum class TextureUsage
{
    Color,
    Normal,
    Mask,
    Data
};

struct TextureBuildSettings
{
    TextureUsage usage = TextureUsage::Data;
    TextureFormat format = TextureFormat::Rgba8;
    float alphaCutoff = 0;
};

// Derive from the final bindings so glTF, FBX and cached models use the same rules.
std::vector<TextureBuildSettings> textureSettings(std::span<const TextureSource> sources,
                                                  std::span<const Material> materials,
                                                  bool supportsBC);

TextureData buildTexture(const TextureSource& source, const TextureBuildSettings& settings,
                         uint32_t maxDimension, JobSystem& jobs);
