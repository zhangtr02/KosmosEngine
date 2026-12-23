#include "EditorCamera.h"

#include "Runtime/FreeFlightController.h"

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

EditorCamera::EditorCamera()
{
    const auto direction = glm::normalize(-position_);
    yaw_ = glm::degrees(glm::atan(direction.z, direction.x));
    pitch_ = glm::degrees(glm::asin(direction.y));
}

void EditorCamera::restore(const EditorCameraState& state)
{
    *this = EditorCamera{};
    settings = state.settings;
    if (state.pose)
    {
        position_ = state.pose->position;
        yaw_ = state.pose->yaw;
        pitch_ = state.pose->pitch;
    }
}

glm::vec3 EditorCamera::forward() const
{
    const float yaw = glm::radians(yaw_);
    const float pitch = glm::radians(pitch_);
    return {glm::cos(pitch) * glm::cos(yaw), glm::sin(pitch), glm::cos(pitch) * glm::sin(yaw)};
}

void EditorCamera::frameModel(glm::vec3 center, float radius, float aspect)
{
    // Fit the model's bounding sphere to the narrower field of view.
    const float tangent = glm::tan(glm::radians(settings.verticalFovDegrees * 0.5f));
    const float halfFov = glm::atan(tangent * std::min(aspect, 1.0f));
    const EditorCamera initial;
    yaw_ = initial.yaw_;
    pitch_ = initial.pitch_;
    const float distance = 1.15f * radius / glm::sin(halfFov);
    position_ = center - forward() * distance;
    settings.farPlane = 0.0f;
    settings.nearPlane = std::clamp(radius * 0.025f, 0.00001f, 0.1f);
}

glm::mat4 EditorCamera::view() const
{
    // Build rotation at the origin so a large eye position cannot round away the direction.
    const auto rotation = glm::lookAt(glm::vec3(0), forward(), glm::vec3(0, 1, 0));
    return glm::translate(rotation, -position_);
}

void EditorCamera::move(const FlightMotion& motion)
{
    position_ += motion.translation;
    yaw_ += motion.yaw;
    pitch_ = std::clamp(pitch_ + motion.pitch, -89.0f, 89.0f);
}
