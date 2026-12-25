#include "ViewportCamera.h"

#include "FreeFlightController.h"
#include "Scene/SceneQuery.h"

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

ViewportCamera::ViewportCamera()
{
    const auto direction = glm::normalize(-position_);
    yaw_ = glm::degrees(glm::atan(direction.z, direction.x));
    pitch_ = glm::degrees(glm::asin(direction.y));
}

void ViewportCamera::restore(const EditorCameraState& state)
{
    *this = ViewportCamera{};
    settings = state.settings;
    if (state.pose)
    {
        position_ = state.pose->position;
        yaw_ = state.pose->yaw;
        pitch_ = state.pose->pitch;
    }
}

glm::vec3 ViewportCamera::forward() const
{
    const float yaw = glm::radians(yaw_);
    const float pitch = glm::radians(pitch_);
    return {glm::cos(pitch) * glm::cos(yaw), glm::sin(pitch), glm::cos(pitch) * glm::sin(yaw)};
}

void ViewportCamera::frameScene(const Scene& scene, float aspect)
{
    const auto bounds = SceneQuery::bounds(scene);
    frameModel(bounds.center(), std::max(bounds.radius(), 0.00001f), aspect);
}

void ViewportCamera::frameModel(glm::vec3 center, float radius, float aspect)
{
    // Fit the model's bounding sphere to the narrower field of view.
    const float tangent = glm::tan(glm::radians(settings.verticalFovDegrees * 0.5f));
    const float halfFov = glm::atan(tangent * std::min(aspect, 1.0f));
    const ViewportCamera initial;
    yaw_ = initial.yaw_;
    pitch_ = initial.pitch_;
    const float distance = 1.15f * radius / glm::sin(halfFov);
    position_ = center - forward() * distance;
    settings.farPlane = 0.0f;
    settings.nearPlane = std::clamp(radius * 0.025f, 0.00001f, 0.1f);
}

glm::mat4 ViewportCamera::view() const
{
    // Build rotation at the origin so a large eye position cannot round away the direction.
    const auto rotation = glm::lookAt(glm::vec3(0), forward(), glm::vec3(0, 1, 0));
    return glm::translate(rotation, -position_);
}

void ViewportCamera::move(const FlightMotion& motion)
{
    position_ += motion.translation;
    yaw_ += motion.yaw;
    pitch_ = std::clamp(pitch_ + motion.pitch, -89.0f, 89.0f);
}
