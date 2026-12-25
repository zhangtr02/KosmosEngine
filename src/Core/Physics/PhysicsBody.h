#pragma once

#include "CollisionFilter.h"
#include "PhysicsMaterial.h"

enum class BodyType
{
    Static,
    Dynamic,
    Kinematic
};

// Snapshot of the body and contact properties needed by the physics world.
struct PhysicsBodySettings
{
    BodyType type;
    float mass;
    bool continuousCollision;
    bool isTrigger;
    PhysicsMaterial material;
    CollisionFilter filter;
};
