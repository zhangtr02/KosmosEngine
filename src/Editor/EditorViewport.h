#pragma once

#include "Math/Ray.h"

#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <optional>

struct EditorViewport
{
    glm::mat4 view;
    glm::vec2 origin;
    glm::vec2 size;
    float aspect;
    float tanHalfFov;
    float nearPlane;
    float uiScale;

    bool clipToNearPlane(glm::vec3& a, glm::vec3& b) const
    {
        const float nearZ = -nearPlane;
        if (a.z > nearZ && b.z > nearZ)
            return false;
        if (a.z > nearZ)
            a = glm::mix(a, b, (nearZ - a.z) / (b.z - a.z));
        else if (b.z > nearZ)
            b = glm::mix(b, a, (nearZ - b.z) / (a.z - b.z));
        return true;
    }

    glm::vec2 projectCamera(glm::vec3 camera) const
    {
        const auto ndc = glm::vec2(camera.x / aspect, -camera.y) / (-camera.z * tanHalfFov);
        return origin + (ndc * 0.5f + 0.5f) * size;
    }

    std::optional<glm::vec2> project(glm::vec3 position) const
    {
        const glm::vec3 camera(view * glm::vec4(position, 1.0f));
        if (-camera.z <= nearPlane)
            return {};
        return projectCamera(camera);
    }

    Ray ray(glm::vec2 mouse) const
    {
        const auto ndc = (mouse - origin) / size * 2.0f - 1.0f;
        const auto inverse = glm::inverse(view);
        const glm::vec3 direction(ndc.x * aspect * tanHalfFov, -ndc.y * tanHalfFov, -1.0f);
        return {glm::vec3(inverse[3]), glm::normalize(glm::mat3(inverse) * direction)};
    }
};
