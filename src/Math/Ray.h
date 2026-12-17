#pragma once

#include "Plane.h"

#include <cmath>
#include <optional>

struct Ray
{
    glm::vec3 origin;
    glm::vec3 direction; // Unit vector.

    glm::vec3 at(float distance) const { return origin + distance * direction; }

    std::optional<float> intersect(const Plane& plane, float minCosine = 1e-6f) const
    {
        const float denominator = glm::dot(direction, plane.normal);
        if (denominator == 0.0f || std::abs(denominator) < minCosine * glm::length(plane.normal))
            return {};
        const float distance = -plane.evaluate(origin) / denominator;
        if (distance < 0.0f)
            return {};
        return distance;
    }
};
