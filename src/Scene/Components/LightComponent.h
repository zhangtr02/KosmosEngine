#pragma once

#include <glm/vec3.hpp>

struct LightComponent
{
    enum class Type
    {
        Point,
        Spot
    };
    Type type = Type::Point;
    glm::vec3 color{1.0f};
    float intensity = 8000.0f; // Candela.
    float range = 1.0f;        // Zero means unlimited.
    float innerAngle = 20.0f;  // Half angles in degrees around local -Z.
    float outerAngle = 30.0f;
    bool castsShadows = false;

    bool operator==(const LightComponent&) const = default;
};
