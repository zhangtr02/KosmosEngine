#pragma once

#include "Visibility.h"
#include <optional>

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
    bool showObjectIds = false;
    std::optional<glm::ivec2> pickPixel;

    bool needsFullPicking() const { return selectedId != 0 || showObjectIds; }
    bool needsPicking() const { return needsFullPicking() || pickPixel.has_value(); }
    void batchOpaque(bool surface);
};

RenderQueue buildRenderQueue(std::span<const Renderable> renderables, const glm::mat4& view);
