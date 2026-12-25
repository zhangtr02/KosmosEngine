#pragma once

#include <glm/gtc/quaternion.hpp>

enum class ColliderShape
{
    Box,
    Sphere,
    Capsule,
    Mesh
};

struct BodyPose
{
    glm::vec3 position;
    glm::quat rotation;
};

// Shared by the physics backend and editor wireframes. Dimensions include world scale.
struct ColliderGeometry
{
    BodyPose pose;
    ColliderShape shape;
    glm::vec3 size;
    float radius;
    float halfCylinder;
    glm::vec3 meshScale{1};
};
