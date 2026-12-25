#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <glm/gtc/quaternion.hpp>
#include <memory>
#include <vector>

struct EncodedImage
{
    std::shared_ptr<const uint8_t> data;
    size_t size{};
    bool operator==(const EncodedImage&) const = default;
};

enum class TextureEncoding
{
    Standard,
    BasisKtx2,
    WebP,
    Dds,
    Rgba8,
    Cooked
};

struct TextureSource
{
    std::filesystem::path path;
    EncodedImage embedded;
    TextureEncoding encoding = TextureEncoding::Standard;
    bool srgb = true;
    bool flatNormal = false; // Fallback: flat normal when true, otherwise white.
    glm::uvec2 extent{};     // Only for raw RGBA pixels packed during import.
    bool hasImage() const { return !path.empty() || embedded.data; }
    bool operator==(const TextureSource& other) const
    {
        return path == other.path && embedded == other.embedded && encoding == other.encoding &&
               srgb == other.srgb && extent == other.extent &&
               (hasImage() || flatNormal == other.flatNormal);
    }
};

struct EnvironmentSource
{
    uint32_t faceSize{};
    float intensity = 1.0f;
    glm::quat rotation{1, 0, 0, 0};
    std::array<glm::vec3, 9> irradiance{};
    std::vector<std::array<TextureSource, 6>> mips;
};
