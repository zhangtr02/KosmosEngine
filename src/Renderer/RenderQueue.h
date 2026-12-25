#pragma once

#include "Assets/ImportedModel.h"
#include "Math/Plane.h"
#include "RenderScene.h"
#include <optional>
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
    bool blend;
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
    bool castsShadow() const { return !blend && !transmission; }
};

struct DrawItem
{
    const Renderable* renderable;
    float viewDepth{};
    // Only batch heads need counts. A single indirect draw still has count 1.
    uint32_t forwardCount{}, depthCount{};
    uint32_t firstCommand{};
    // Nonzero offsets point to a GPU count followed by the packed commands.
    uint32_t forwardCompact{}, depthCompact{};
};

struct RenderQueue
{
    uint32_t culled = 0;
    uint32_t commandCount = 0;
    bool hasBindless = false;
    std::vector<DrawItem> opaque;
    std::vector<DrawItem> transmissive;
    std::vector<DrawItem> blended;
    bool needsTransmissionBackground = false;
    uint32_t selectedId = 0;
    std::optional<glm::ivec2> pickPixel;

    bool needsPicking() const { return selectedId != 0 || pickPixel.has_value(); }
    void batchOpaque(bool surface);
};

// Keep both the instances and renderables alive through command recording.
std::vector<Renderable> prepareRenderables(std::span<const PreparedInstance> instances,
                                           const glm::mat4& clip, uint32_t gpuLimit,
                                           JobSystem& jobs);
RenderQueue buildRenderQueue(std::span<const Renderable> renderables, const glm::mat4& view);
