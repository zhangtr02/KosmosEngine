#pragma once

#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

struct Transform
{
    glm::vec3 position{0.0f};
    glm::vec3 rotation{0.0f}; // Local Euler angles in degrees, as edited by the gizmo.
    glm::vec3 scale{1.0f};
    glm::vec3 skew{0.0f}; // Reparenting under a non-uniform scale can introduce shear.

    glm::mat4 matrix() const;
    glm::mat4 matrix(const glm::quat& orientation) const;
    bool setMatrix(const glm::dmat4& matrix);
    bool operator==(const Transform&) const = default;
};
