#pragma once

#include "Assets/Model/Mesh.h"
#include "Math/Plane.h"
#include "RenderScene.h"
#include <span>
#include <vector>

class JobSystem;
struct GpuModel;
struct PreparedInstance
{
    const ModelInstance* source;
    uint32_t objectId;
    uint32_t jointOffset;
    uint32_t morphOffset;
    uint32_t materialOffset;
    std::span<const glm::mat4> joints;
    std::span<const float> weights;
    std::span<const MaterialValues> materials;
    std::span<const MeshPrimitive> primitives{};
    std::span<const Material> definitions{};
    std::span<const uint8_t> indexedMaterials{};
    const GpuModel* gpu{};
};

// The camera path is fixed before visibility testing, independent of batch size.
enum class DrawPath : uint8_t
{
    Direct,
    Indirect
};

// Frame-local data shared by camera, picking and shadow draws. Bit 0 is the camera,
// the remaining bits identify individual shadow views.
struct Renderable
{
    static constexpr uint32_t cameraBit = 1;
    const PreparedInstance* instance{};
    const MeshPrimitive* primitive;
    const Aabb* bounds;
    glm::mat4 transform;
    bool mirrored;
    bool doubleSided;
    AlphaMode alphaMode;
    bool transmission;
    DrawPath path = DrawPath::Direct;
    uint32_t visibility = 0;

    bool supportsBindless() const
    {
        const auto table = instance->indexedMaterials;
        return !table.empty() && table[primitive->materialIndex];
    }

    // Material groups on a rigid node share its local bounds and transform.
    bool sharesBounds(const Renderable& other) const
    {
        return instance == other.instance && bounds == other.bounds;
    }
    bool intersects(const glm::mat4& clip, std::span<const Plane> planes = {}) const;
    bool blended() const { return alphaMode == AlphaMode::Blend; }
    bool castsShadow() const { return !blended() && !transmission; }
};

// Keep both the instances and renderables alive through command recording.
std::vector<Renderable> prepareRenderables(std::span<const PreparedInstance> instances,
                                           const glm::mat4& clip, uint32_t gpuLimit,
                                           JobSystem& jobs);
