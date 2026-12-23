#pragma once

#include "Math/Ray.h"
#include "Scene/Entity.h"

// World-space hit. A ray starting inside a solid has zero distance and no surface normal.
struct RaycastHit
{
    Entity entity;
    glm::vec3 position;
    glm::vec3 normal;
    float distance;
};
