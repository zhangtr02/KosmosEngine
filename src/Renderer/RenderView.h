#pragma once

#include "Math/Aabb.h"
#include <glm/mat4x4.hpp>

struct RenderView
{
    glm::mat4 view;
    glm::mat4 projection;
    float nearPlane;
    float farPlane;
    Aabb bounds;
};
