#include "EditorCamera.h"

#include <GLFW/glfw3.h>
#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

namespace
{
// Use Filament's logarithmic wheel curve as a multiplier on the distance-based speed.
constexpr float halfSpeedSteps = 40.0f;
constexpr float maxSpeedMultiplier = 10.0f;
constexpr float maxCruiseSpeed = 80.0f;
constexpr float maxFlightSpeed = 200.0f;
constexpr float flightDamping = 15.0f;
constexpr float boostMultiplier = 10.0f;
} // namespace

EditorCamera::EditorCamera()
{
    const auto direction = glm::normalize(-position_);
    yaw_ = glm::degrees(glm::atan(direction.z, direction.x));
    pitch_ = glm::degrees(glm::asin(direction.y));
}

void EditorCamera::setPose(const CameraPose& pose)
{
    *this = EditorCamera{};
    position_ = pose.position;
    yaw_ = pose.yaw;
    pitch_ = pose.pitch;
    nearPlane_ = pose.nearPlane;
}

glm::vec3 EditorCamera::forward() const
{
    const float yaw = glm::radians(yaw_);
    const float pitch = glm::radians(pitch_);
    return {glm::cos(pitch) * glm::cos(yaw), glm::sin(pitch), glm::cos(pitch) * glm::sin(yaw)};
}

void EditorCamera::frameModel(glm::vec3 center, float radius, float aspect,
                              float verticalFovDegrees)
{
    // Fit the model's bounding sphere to the narrower field of view.
    const float tangent = glm::tan(glm::radians(verticalFovDegrees * 0.5f));
    const float halfFov = glm::atan(tangent * std::min(aspect, 1.0f));
    const EditorCamera initial;
    yaw_ = initial.yaw_;
    pitch_ = initial.pitch_;
    const float distance = 1.15f * radius / glm::sin(halfFov);
    position_ = center - forward() * distance;
    nearPlane_ = std::clamp(radius * 0.025f, 0.00001f, 0.1f);
    velocity_ = glm::vec3(0.0f);
}

glm::mat4 EditorCamera::view() const
{
    return glm::lookAt(position_, position_ + forward(), glm::vec3(0.0f, 1.0f, 0.0f));
}

void EditorCamera::update(GLFWwindow* window, float deltaTime, float navigationDistance,
                          float panPixelScale, float wheel, bool captureMouse, bool captureKeyboard)
{
    const float cruiseSpeed = std::min(0.5f * navigationDistance, maxCruiseSpeed);
    const bool focused =
        glfwGetWindowAttrib(window, GLFW_FOCUSED) && !glfwGetWindowAttrib(window, GLFW_ICONIFIED);
    auto navigation = Navigation::None;
    if (focused && !captureMouse)
    {
        if (glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS)
            navigation = Navigation::Look;
        else if (glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_MIDDLE) == GLFW_PRESS)
            navigation = Navigation::Pan;
    }
    const bool wasNavigating = navigating();
    if (navigation != navigation_)
    {
        velocity_ = glm::vec3(0.0f);
        const bool capture = navigation != Navigation::None;
        if (capture != wasNavigating)
            glfwSetInputMode(window, GLFW_CURSOR,
                             capture ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
        glfwGetCursorPos(window, &cursorX_, &cursorY_);
        navigation_ = navigation;
    }
    if (!navigating())
    {
        if (focused && !captureMouse && !wasNavigating && wheel != 0.0f)
        {
            position_ += forward() * (wheel * cruiseSpeed * 0.2f);
        }
        return;
    }

    double x, y;
    glfwGetCursorPos(window, &x, &y);
    const float dx = static_cast<float>(x - cursorX_), dy = static_cast<float>(y - cursorY_);
    cursorX_ = x;
    cursorY_ = y;

    if (navigation_ == Navigation::Pan)
    {
        const auto forwardDirection = forward();
        const auto right =
            glm::normalize(glm::cross(forwardDirection, glm::vec3(0.0f, 1.0f, 0.0f)));
        const auto up = glm::cross(right, forwardDirection);
        position_ += (-right * dx + up * dy) * (navigationDistance * panPixelScale);
        return;
    }

    yaw_ += dx * 0.1f;
    pitch_ = std::clamp(pitch_ - dy * 0.1f, -89.0f, 89.0f);
    speedStep_ = std::clamp(speedStep_ + wheel, -halfSpeedSteps, halfSpeedSteps);

    if (captureKeyboard)
    {
        velocity_ = glm::vec3(0.0f);
        return;
    }
    const auto front = forward();
    const auto right = glm::normalize(glm::cross(front, glm::vec3(0.0f, 1.0f, 0.0f)));
    glm::vec3 movement(0.0f);
    if (glfwGetKey(window, GLFW_KEY_W) == GLFW_PRESS)
        movement += front;
    if (glfwGetKey(window, GLFW_KEY_S) == GLFW_PRESS)
        movement -= front;
    if (glfwGetKey(window, GLFW_KEY_D) == GLFW_PRESS)
        movement += right;
    if (glfwGetKey(window, GLFW_KEY_A) == GLFW_PRESS)
        movement -= right;
    if (glfwGetKey(window, GLFW_KEY_Q) == GLFW_PRESS)
        movement.y -= 1.0f;
    if (glfwGetKey(window, GLFW_KEY_E) == GLFW_PRESS)
        movement.y += 1.0f;
    glm::vec3 targetVelocity(0.0f);
    if (glm::dot(movement, movement) > 0.0f)
    {
        const bool boost = glfwGetKey(window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS ||
                           glfwGetKey(window, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS;
        const float multiplier = std::pow(maxSpeedMultiplier, speedStep_ / halfSpeedSteps);
        const float speed = cruiseSpeed * multiplier * (boost ? boostMultiplier : 1.0f);
        targetVelocity = glm::normalize(movement) * std::min(speed, maxFlightSpeed);
    }

    // Integrate exponential damping over the frame, including the distance during acceleration.
    const float weight = 1.0f - std::exp(-flightDamping * deltaTime);
    const glm::vec3 deltaVelocity = (targetVelocity - velocity_) * weight;
    velocity_ += deltaVelocity;
    position_ += targetVelocity * deltaTime - deltaVelocity / flightDamping;
}
