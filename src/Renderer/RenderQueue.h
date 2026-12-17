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
};
struct DrawItem
{
    const RenderInstance* instance;
    const Draw* part;
    float viewDepth{};
};
struct RenderQueue
{
    uint32_t culled = 0;
    std::vector<DrawItem> opaque;
    std::vector<DrawItem> transmissive;
    std::vector<DrawItem> blended;
    std::vector<DrawItem> shadowCasters;
    bool needsTransmissionBackground = false;
    uint32_t selectedId = 0;
    std::optional<glm::ivec2> pickPixel;

    bool needsPicking() const { return selectedId != 0 || pickPixel.has_value(); }
};
struct DrawCuller
{
    const glm::mat4& clip;
    std::span<const Plane> casterPlanes{};
    const ModelInstance* testedInstance{};
    uint32_t testedNode{};
    bool nodeOutside{};

    bool visible(const ModelInstance& instance, const Draw& part);
};

// Items borrow the instance and its model data through command recording.
RenderQueue buildRenderQueue(std::span<const RenderInstance> instances, const glm::mat4& view,
                             const glm::mat4& clip, bool collectShadowCasters);
