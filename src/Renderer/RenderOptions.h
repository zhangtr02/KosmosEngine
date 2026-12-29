#pragma once

#include "DebugView.h"
#include <cstdint>
#include <glm/vec2.hpp>
#include <optional>

// Framebuffer pixels. Picking is relative to the viewport origin.
struct Viewport
{
    glm::ivec2 origin{};
    glm::uvec2 size{};
};

struct RenderOptions
{
    Viewport viewport;
    uint32_t selectedObject = 0;
    std::optional<glm::ivec2> pickPixel;
    DebugView debugView = DebugView::Lit;
};
