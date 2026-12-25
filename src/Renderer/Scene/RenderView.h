#pragma once

#include "Core/Rendering/CameraSettings.h"
#include "Math/Aabb.h"
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <span>

struct ModelInstance;

struct RenderView
{
    glm::mat4 view;
    glm::mat4 projection;
    float nearPlane;
    float farPlane;
    Aabb bounds;
};

RenderView buildRenderView(std::span<const ModelInstance> instances, const CameraView& camera,
                           glm::uvec2 viewport);
