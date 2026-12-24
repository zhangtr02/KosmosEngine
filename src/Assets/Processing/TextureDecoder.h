#pragma once

#include "Assets/TextureData.h"
#include <cstdint>
#include <filesystem>
#include <glm/vec4.hpp>
#include <memory>
#include <vector>

struct EncodedImage;
struct TextureSource;
struct EnvironmentSource;

EncodedImage readEncodedImage(const std::filesystem::path& path);
TextureData decodeTexture(const TextureSource& source, uint32_t maxDimension);
bool hasDdsCutout(const TextureSource& source);

struct HdrPanorama
{
    uint32_t width, height;
    std::shared_ptr<const float> pixels;
};

HdrPanorama decodeHdrPanorama(const std::filesystem::path& path, uint32_t maxDimension);

struct DecodedEnvironment
{
    uint32_t width{}, height{};
    std::vector<glm::vec4> radiance;
    std::vector<size_t> mipOffsets;
};

DecodedEnvironment decodeEnvironment(const EnvironmentSource& source, uint32_t maxDimension);
