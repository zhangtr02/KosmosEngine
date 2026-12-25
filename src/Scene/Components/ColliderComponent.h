#pragma once

#include "Core/Physics/ColliderGeometry.h"
#include "Core/Physics/CollisionFilter.h"
#include "Core/Physics/PhysicsMaterial.h"
#include <optional>

// Local dimensions. Box size and capsule height are full lengths, including the caps.
struct ColliderComponent
{
    ColliderShape shape = ColliderShape::Box;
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

std::optional<ColliderGeometry> worldCollider(const ColliderComponent& collider,
                                              const glm::mat4& world);
