#pragma once

#include "Scene/Components/ColliderComponent.h"
#include <glm/gtc/quaternion.hpp>
#include <optional>

struct BodyPose
{
    glm::vec3 position;
    glm::quat rotation;
};

// Shared by the physics backend and editor wireframes. Dimensions include world scale.
struct ColliderGeometry
{
    BodyPose pose;
    ColliderComponent::Shape shape;
    glm::vec3 size;
    float radius;
    float halfCylinder;
    glm::vec3 meshScale{1};
};

std::optional<ColliderGeometry> worldCollider(const ColliderComponent& collider,
                                              const glm::mat4& world);
