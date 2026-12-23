#pragma once

#include "Scene/CollisionFilter.h"
#include "Scene/PhysicsMaterial.h"
#include <glm/vec3.hpp>

// Local dimensions. Box size and capsule height are full lengths, including the caps.
struct ColliderComponent
{
    enum class Shape
    {
        Box,
        Sphere,
        Capsule,
        Mesh
    };
    Shape shape = Shape::Box;
    glm::vec3 center{};
    glm::vec3 size{1.0f};
    float radius = 0.5f;
    float height = 2.0f;
    PhysicsMaterial material;
    CollisionFilter filter;
    bool isTrigger = false;
    bool enabled = true; // Body = None keeps the collider and body settings for later.

    bool operator==(const ColliderComponent&) const = default;
};
