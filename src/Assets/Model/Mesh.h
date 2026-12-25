#pragma once

#include "Material.h"
#include <algorithm>
#include <array>
#include <cstdint>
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
