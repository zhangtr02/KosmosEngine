#pragma once

#include "Plane.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

struct Ray
{
    glm::vec3 origin;
    glm::vec3 direction; // Unit vector.

    glm::vec3 at(float distance) const { return origin + distance * direction; }

    // Intersect the three axis intervals. A ray starting inside enters at zero.
    std::optional<float> intersect(const Aabb& box) const
    {
        float enter = 0.0f, exit = std::numeric_limits<float>::infinity();
        for (int i = 0; i < 3; ++i)
        {
            if (direction[i] == 0.0f)
            {
                if (origin[i] < box.minimum[i] || origin[i] > box.maximum[i])
                    return {};
                continue;
            }
            const float a = (box.minimum[i] - origin[i]) / direction[i];
            const float b = (box.maximum[i] - origin[i]) / direction[i];
            enter = std::max(enter, std::min(a, b));
            exit = std::min(exit, std::max(a, b));
            if (enter > exit)
                return {};
        }
        return enter;
    }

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
