#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

enum MaterialTextureSlot
{
    BaseColorSlot,
    NormalSlot,
    MetallicRoughnessSlot,
    OcclusionSlot,
    EmissiveSlot,
    BaseTextureCount,
    SpecularSlot = BaseTextureCount,
    SpecularColorSlot,
    ClearcoatSlot,
    ClearcoatRoughnessSlot,
    ClearcoatNormalSlot,
    SheenColorSlot,
    SheenRoughnessSlot,
    AnisotropySlot,
    IridescenceSlot,
    IridescenceThicknessSlot,
    TransmissionSlot,
    ThicknessSlot,
    DiffuseTransmissionSlot,
    DiffuseTransmissionColorSlot,
    RetroreflectionSlot,
    MaterialTextureCount
};

inline constexpr size_t advancedUvPairs = (MaterialTextureCount - BaseTextureCount + 1) / 2;

struct TextureTransform
{
    glm::vec2 offset{0.0f};
    glm::vec2 scale{1.0f};
    float rotation = 0.0f;
};

struct AdvancedMaterial
{
    glm::vec4 specular{1.0f};                          // RGB color, strength.
    glm::vec4 clearcoat{0.0f};                         // Strength, roughness, normal scale, unused.
    glm::vec4 sheen{0.0f};                             // RGB color, roughness.
    glm::vec4 anisotropy{0.0f, 1.0f, 0.0f, 0.0f};      // Strength, cos, sin, has texture.
    glm::vec4 iridescence{0.0f, 1.3f, 100.0f, 400.0f}; // Strength, IOR, min/max nm.
    glm::vec4 workflow{1.5f, 1.0f, 0.0f,
                       0.0f};     // IOR, glossiness, legacy workflow, retroreflection.
    glm::vec4 transmission{0.0f}; // Factor, local thickness, dispersion, unused.
    glm::vec4 attenuation{1.0f, 1.0f, 1.0f, 0.0f}; // RGB, world distance (zero means infinity).
    glm::vec4 diffuseTransmission{1, 1, 1, 0};     // RGB transmission color, factor.
    glm::vec4 scattering{0.0f};                    // RGB scattering albedo, unused.
};

struct MaterialValues
{
    glm::vec4 baseColorFactor{1.0f};
    glm::vec3 emissiveFactor{0.0f};
    float emissiveStrength = 1.0f;
    float normalScale = 0.0f;
    float metallicFactor = 1.0f;
    float roughnessFactor = 1.0f;
    float occlusionStrength = 1.0f;
    float alphaCutoff = 0.5f;
    std::array<TextureTransform, MaterialTextureCount> uv;
    AdvancedMaterial advanced;
    uint32_t gpuIndex = 0;
    bool animatedUv = false;
};

enum class AlphaMode
{
    Opaque,
    Mask,
    Blend
};

enum class TextureWrap
{
    Repeat,
    MirroredRepeat,
    ClampToEdge
};

enum class MipFilter
{
    None,
    Nearest,
    Linear
};

struct TextureSampler
{
    TextureWrap wrapU = TextureWrap::Repeat;
    TextureWrap wrapV = TextureWrap::Repeat;
    MipFilter mip = MipFilter::Linear;
    bool nearestMin = false;
    bool nearestMag = false;
    bool operator==(const TextureSampler&) const = default;
};

struct MaterialTexture
{
    uint32_t image{};
    TextureSampler sampler;
};

struct Material : MaterialValues
{
    std::array<MaterialTexture, MaterialTextureCount> textures;
    AlphaMode alphaMode = AlphaMode::Opaque;
    bool doubleSided = false;
    bool unlit = false;
};
