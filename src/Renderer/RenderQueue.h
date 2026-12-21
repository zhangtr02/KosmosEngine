#pragma once

#include "Math/Plane.h"
#include "RenderTypes.h"
#include <optional>
#include <vector>

struct RenderInstance
{
    const ModelInstance* source;
    uint32_t objectId;
    uint32_t jointOffset;
    uint32_t morphOffset;
    uint32_t materialOffset;
    std::span<const glm::mat4> joints;
    std::span<const float> weights;
    std::span<const MaterialValues> materials;
    std::span<const Draw> parts{};
    std::span<const Material> definitions{};
    std::span<const uint8_t> indexedMaterials{};
};

// Frame-local data shared by camera, picking and shadow draws. Bit 0 is the camera,
// the remaining bits identify individual shadow views.
struct Renderable
{
    static constexpr uint32_t cameraBit = 1;
    const RenderInstance* instance;
    const Draw* part;
    const Aabb* bounds;
    glm::mat4 transform;
    bool mirrored;
    bool doubleSided;
    bool blend;
    bool transmission;
    bool batchable = false;
    bool deferCull = false;
    bool indexed = false;
    uint32_t visibility = 0;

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
    // A same-material batch defers culling to the GPU. Forward may combine these
    // with CPU-visible draws, while Surface keeps the original material boundaries.
    uint32_t sharedCount{}, depthCount{}, bindlessCount{};
    uint32_t forwardCount() const { return bindlessCount ? bindlessCount : sharedCount; }
    uint32_t firstCommand{};
};

struct RenderQueue
{
    uint32_t culled = 0;
    uint32_t commandCount = 0;
    bool hasDeferredCulling = false;
    bool hasBindless = false;
    std::vector<DrawItem> opaque;
    std::vector<DrawItem> transmissive;
    std::vector<DrawItem> blended;
    bool needsTransmissionBackground = false;
    uint32_t selectedId = 0;
    std::optional<glm::ivec2> pickPixel;

    bool needsPicking() const { return selectedId != 0 || pickPixel.has_value(); }
    void batchOpaque(const glm::mat4& clip, bool plainDepth);
};

// Keep both the instances and renderables alive through command recording.
std::vector<Renderable> prepareRenderables(std::span<const RenderInstance> instances,
                                           const glm::mat4& clip, uint32_t gpuLimit);
RenderQueue buildRenderQueue(std::span<const Renderable> renderables, const glm::mat4& view);
