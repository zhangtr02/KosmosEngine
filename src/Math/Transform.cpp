#include "Transform.h"

#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtx/euler_angles.hpp>
#include <glm/gtx/matrix_decompose.hpp>

#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

glm::mat4 Transform::matrix() const { return matrix(glm::quat(glm::radians(rotation))); }

glm::mat4 Transform::matrix(const glm::quat& orientation) const
{
    if (skew == glm::vec3(0.0f))
        return glm::scale(glm::translate(glm::mat4(1.0f), position) * glm::mat4_cast(orientation),
                          scale);
    return glm::recompose(scale, orientation, position, skew, glm::vec4(0, 0, 0, 1));
}

bool Transform::setMatrix(const glm::dmat4& matrix)
{
    glm::dvec3 translation, scaling, shear, angles;
    glm::dquat orientation;
    glm::dvec4 perspective;
    if (!std::isfinite(glm::determinant(matrix)) ||
        !glm::decompose(matrix, scaling, orientation, translation, shear, perspective))
        return false;

    // Match the Z * Y * X order used by glm::quat(Euler angles).
    glm::extractEulerAngleZYX(glm::mat4_cast(orientation), angles.z, angles.y, angles.x);
    position = glm::vec3(translation);
    rotation = glm::vec3(glm::degrees(angles));
    scale = glm::vec3(scaling);
    skew = glm::vec3(shear);
    return true;
}
