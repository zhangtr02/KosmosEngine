#pragma once

#include "Scene/SceneInstances.h"
#include <span>

struct RenderView
{
    glm::mat4 view;
    glm::mat4 projection;
    float nearPlane;
    float farPlane;
    Aabb bounds;
};
