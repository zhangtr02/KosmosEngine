#pragma once

// Contact properties shared by all collider shapes.
struct PhysicsMaterial
{
    float friction = 0.5f;
    float restitution = 0.0f;

    bool operator==(const PhysicsMaterial&) const = default;
};
