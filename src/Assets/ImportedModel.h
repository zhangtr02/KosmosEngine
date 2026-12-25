#pragma once

#include "Cache/CacheKey.h"
#include "ModelScene.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <memory>
#include <string>
#include <vector>

struct Vertex
{
    glm::vec3 position;
    std::array<glm::vec2, BaseTextureCount> uv{};
    glm::vec3 normal{0.0f};
    glm::vec4 tangent{0.0f, 0.0f, 0.0f, 1.0f};
    glm::vec4 color{1.0f};
    std::array<uint16_t, 4> joints{};
    glm::vec4 weights{0.0f};
    std::array<uint32_t, 2> morph{}; // First delta and target count.
    uint32_t advancedUv{};           // First packed UV pair plus one.

    void addInfluence(uint16_t joint, float weight);
    bool normalizeWeights();
};

struct MorphDelta
{
    glm::vec4 position{0.0f};
    glm::vec4 normal{0.0f};
    glm::vec4 tangent{0.0f};
};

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

inline constexpr uint32_t noSkin = UINT32_MAX;

enum class PrimitiveTopology
{
    Triangles,
    Lines,
    Points,
    Count
};

struct MeshPrimitive
{
    uint32_t firstIndex{};
    uint32_t indexCount{};
    int32_t vertexOffset{};
    uint32_t materialIndex{};
    glm::vec3 center{}; // Mesh-local center for opaque and transparent sorting.
    uint32_t node{};
    uint32_t skin = noSkin; // First joint of this skin in the scene palette.
    uint32_t morphCount{};
    uint32_t firstInstance{}; // One-based matrix index, zero for an ordinary draw.
    uint32_t instanceCount = 1;
    PrimitiveTopology topology = PrimitiveTopology::Triangles;
    bool hasNormals = true;
    bool flatMorphNormals = false;
    bool deriveTangent = false;
    std::vector<uint32_t> variants;
    bool defaultMaterial = true;

    bool usesVariant(uint32_t variant) const
    {
        return defaultMaterial != (std::ranges::find(variants, variant) != variants.end());
    }
};

struct XmpMetadata
{
    std::string title;
    std::string author;
    std::string description;
};

struct ImportedModel
{
    // Computed once after import, before any GPU-specific packing.
    CacheKey::Hash geometryKey{};
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<TextureSource> textures;
    std::vector<Material> materials;
    std::vector<MeshPrimitive> primitives;
    std::vector<MorphDelta> morphDeltas;
    std::vector<glm::vec4> advancedUvs;
    std::vector<glm::mat4> instanceTransforms;
    std::optional<EnvironmentSource> environment;
    std::optional<XmpMetadata> xmp;
    ModelScene scene;
    Aabb bounds{};

    void prepareGeometryKey();
    uint32_t addTexture(TextureSource texture);
    glm::vec3 restPosition(const MeshPrimitive& primitive, const Vertex& vertex) const;
    void includeJointBounds(const MeshPrimitive& primitive, const Vertex& vertex);
};

enum class ImportStage
{
    Reading,
    BuildingMeshes,
    GeneratingTangents,
    ReadingAnimation,
    UploadingGeometry,
    UploadingTextures,
    Finalizing
};

using ImportProgress = std::function<void(ImportStage)>;
