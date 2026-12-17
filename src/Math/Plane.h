#pragma once

#include "Aabb.h"

#include <cmath>
#include <optional>

// Inside is dot(normal, point) + offset >= 0. Only unit normals give signed distances.
struct Plane
{
    glm::vec3 normal;
    float offset;

    Plane(glm::vec3 n, float d) : normal(n), offset(d) {}
    explicit Plane(glm::vec4 equation) : normal(equation), offset(equation.w) {}
    bool operator==(const Plane&) const = default;

    glm::vec4 coefficients() const { return {normal, offset}; }
    float evaluate(glm::vec3 point) const { return glm::dot(normal, point) + offset; }

    std::optional<Plane> normalized(float minLength = 0.0f) const
    {
        const float length = glm::length(normal);
        if (length <= minLength)
            return {};
        return Plane(coefficients() / length);
    }

    // Substitute worldPoint = worldFromLocal * localPoint in the plane equation.
    Plane toLocal(const glm::mat4& worldFromLocal) const
    {
        return Plane(glm::transpose(worldFromLocal) * coefficients());
    }

    bool outside(const Aabb& bounds) const
    {
        const float distance = evaluate(bounds.center());
        const float radius = bounds.projectedRadius(normal);
        // Keep boxes touching the plane, even with roundoff in the clip matrix.
        return distance + radius < -1e-5f * (std::abs(distance) + radius + 1.0f);
    }
};
