#pragma once

struct RigidBodyComponent
{
    enum class Type
    {
        Static,
        Dynamic,
        Kinematic
    };
    Type type = Type::Static;
    float mass = 1.0f; // Kilograms, dynamic bodies only.
    bool continuousCollision = false;

    bool operator==(const RigidBodyComponent&) const = default;
};
