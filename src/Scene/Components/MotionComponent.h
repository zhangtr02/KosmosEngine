#pragma once

#include <glm/vec3.hpp>

// One period is a round trip in parent space and a continuous turn by rotation degrees.
struct MotionComponent
{
    glm::vec3 translation{};
    glm::vec3 rotation{};
    float period = 4.0f;
    bool enabled = true;

    bool operator==(const MotionComponent&) const = default;
};
