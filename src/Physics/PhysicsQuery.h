#pragma once

#include "Core/Physics/ColliderGeometry.h"
#include "Math/Ray.h"
#include "Scene/Entity.h"

struct PhysicsQueryFilter
{
    uint32_t mask = UINT32_MAX;
    Entity exclude{};
    bool includeTriggers = false;
    Entity excludeAlso{};
};

// World-space hit. A ray starting inside a solid has zero distance and no surface normal.
struct RaycastHit
{
    Entity entity;
    glm::vec3 position;
    glm::vec3 normal;
    float distance;
};

// Closest blocking contact along a displacement. Tangent and separating hits are skipped.
// The normal points away from the obstacle. Fraction is in [0, 1].
struct ShapeCastHit
{
    Entity entity;
    glm::vec3 position;
    glm::vec3 normal;
    float fraction;
    float distance;
};

struct OverlapHit
{
    Entity entity;
    glm::vec3 normal;
    float penetrationDepth;
};
