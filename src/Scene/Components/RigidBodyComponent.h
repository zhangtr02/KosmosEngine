#pragma once

#include "Core/Physics/PhysicsBody.h"

struct RigidBodyComponent
{
    BodyType type = BodyType::Static;
    float mass = 1.0f; // Kilograms, dynamic bodies only.
    bool continuousCollision = false;

    bool operator==(const RigidBodyComponent&) const = default;
};
