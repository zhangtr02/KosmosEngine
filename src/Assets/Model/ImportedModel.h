#pragma once

#include "Assets/Cache/CacheKey.h"
#include "Assets/Textures/TextureSource.h"
#include "Mesh.h"
#include "ModelAsset.h"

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
