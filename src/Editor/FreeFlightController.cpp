#include "FreeFlightController.h"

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

glm::mat3 FlightMotion::rotate(const glm::mat3& axes) const
{
    const auto turn = glm::rotate(glm::mat4(1), glm::radians(-yaw), glm::vec3(0, 1, 0));
    return glm::mat3(glm::rotate(turn * glm::mat4(axes), glm::radians(pitch), glm::vec3(1, 0, 0)));
}

void FreeFlightController::stop(GLFWwindow* window)
{
    if (navigating())
    {
        glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
        waitForRelease_ = true;
    }
    mode_ = Mode::Idle;
    velocity_ = glm::vec3(0);
}

FlightMotion FreeFlightController::update(GLFWwindow* window, const CameraView& view,
                                          float deltaTime, float distance, float viewportHeight,
                                          float wheel, bool allowKeyboard)
{
    FlightMotion motion;
    const bool look = glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS;
    const bool pan = glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_MIDDLE) == GLFW_PRESS;
    if (!glfwGetWindowAttrib(window, GLFW_FOCUSED) || glfwGetWindowAttrib(window, GLFW_ICONIFIED))
    {
        stop(window);
        return motion;
    }
    // Esc can change camera while the right mouse button is still down.
    if (waitForRelease_)
    {
        waitForRelease_ = look || pan;
        if (waitForRelease_)
            return motion;
    }

    const auto mode = look ? Mode::Look : pan ? Mode::Pan : Mode::Idle;
    if (mode != mode_)
    {
        velocity_ = glm::vec3(0);
        if (mode == Mode::Idle)
        {
            glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
            mode_ = mode;
            return motion;
        }
        if (!navigating())
            glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
        glfwGetCursorPos(window, &cursorX_, &cursorY_);
        mode_ = mode;
    }

    const float cruiseSpeed = std::min(0.5f * distance, maxCruiseSpeed);
    const auto axes = glm::transpose(glm::mat3(view.view));
    if (!navigating())
    {
        motion.translation = -axes[2] * (wheel * cruiseSpeed * 0.2f);
        return motion;
    }

    double x, y;
    glfwGetCursorPos(window, &x, &y);
    const float dx = static_cast<float>(x - cursorX_), dy = static_cast<float>(y - cursorY_);
    cursorX_ = x;
    cursorY_ = y;

    if (mode_ == Mode::Pan)
    {
        const float scale =
            2.0f * glm::tan(glm::radians(view.settings.verticalFovDegrees * 0.5f)) / viewportHeight;
        motion.translation = (-axes[0] * dx + axes[1] * dy) * (distance * scale);
        return motion;
    }

    motion.yaw = dx * 0.1f;
    motion.pitch = -dy * 0.1f;
    // Do not snap an existing vertical camera to the pitch limit on mouse capture.
    const float elevation = glm::degrees(std::asin(std::clamp(-axes[2].y, -1.0f, 1.0f)));
    motion.pitch = std::clamp(motion.pitch, std::min(0.0f, -89.0f - elevation),
                              std::max(0.0f, 89.0f - elevation));
    speedStep_ = std::clamp(speedStep_ + wheel, -halfSpeedSteps, halfSpeedSteps);
    if (!allowKeyboard)
    {
        velocity_ = glm::vec3(0);
        return motion;
    }
    const auto rotated = motion.rotate(axes);
    const auto front = -rotated[2];
    const auto right = rotated[0];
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
    motion.translation = targetVelocity * deltaTime - deltaVelocity / flightDamping;
    return motion;
}
