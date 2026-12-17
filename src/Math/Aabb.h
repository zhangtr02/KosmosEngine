#pragma once

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <limits>

// Axis-aligned bounding box. An empty box is the identity for expand().
struct Aabb
{
    glm::vec3 minimum{std::numeric_limits<float>::max()};
    glm::vec3 maximum{std::numeric_limits<float>::lowest()};

    glm::vec3 center() const { return (minimum + maximum) * 0.5f; }
    glm::vec3 extent() const { return (maximum - minimum) * 0.5f; }
    float radius() const { return glm::length(extent()); }

    // Half the length of the box projected onto an axis.
    float projectedRadius(glm::vec3 axis) const { return glm::dot(glm::abs(axis), extent()); }

    float distanceTo(glm::vec3 point) const
    {
        return glm::distance(point, glm::clamp(point, minimum, maximum));
    }

    Aabb scaled(glm::vec3 scale) const
    {
        const auto a = minimum * scale;
        const auto b = maximum * scale;
        return {glm::min(a, b), glm::max(a, b)};
    }

    void expand(glm::vec3 point)
    {
        minimum = glm::min(minimum, point);
        maximum = glm::max(maximum, point);
    }
    void expand(const Aabb& box)
    {
        minimum = glm::min(minimum, box.minimum);
        maximum = glm::max(maximum, box.maximum);
    }

    Aabb transformed(const glm::mat4& transform) const
    {
        const auto c = glm::vec3(transform * glm::vec4(center(), 1.0f));
        const auto e = extent();
        const auto halfSize = glm::abs(glm::vec3(transform[0])) * e.x +
                              glm::abs(glm::vec3(transform[1])) * e.y +
                              glm::abs(glm::vec3(transform[2])) * e.z;
        return {c - halfSize, c + halfSize};
    }
};
