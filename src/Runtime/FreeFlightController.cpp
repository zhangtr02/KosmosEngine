#include "FreeFlightController.h"
#include "Input/Input.h"
#include "Scene/Systems/CameraSystem.h"

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

FlightInput FlightInput::from(const Input& input)
{
    const auto axis = [&](Key positive, Key negative)
    {
        return float(input.isDown(positive)) - float(input.isDown(negative));
    };
    return {{axis(Key::D, Key::A), axis(Key::E, Key::Q), axis(Key::W, Key::S)},
            input.mouseDelta(),
            input.isDown(Key::LeftShift) || input.isDown(Key::RightShift)};
}

glm::mat3 FlightMotion::rotate(const glm::mat3& axes) const
{
    const auto turn = glm::rotate(glm::mat4(1), glm::radians(-yaw), glm::vec3(0, 1, 0));
    return glm::mat3(glm::rotate(turn * glm::mat4(axes), glm::radians(pitch), glm::vec3(1, 0, 0)));
}

bool FlightMotion::apply(Scene& scene, Entity camera, const CameraView& view) const
{
    if (!turning() && translation == glm::vec3(0))
        return false;
    std::optional<glm::mat3> orientation;
    if (turning())
        orientation = rotate(glm::transpose(glm::mat3(view.view)));
    return CameraSystem::move(scene, camera, translation, orientation);
}

FlightMotion FreeFlightController::update(const FlightInput& input, const CameraView& view,
                                          float deltaTime, float speed, float sensitivity)
{
    constexpr float flightDamping = 15.0f;
    FlightMotion motion;
    const auto axes = glm::transpose(glm::mat3(view.view));
    motion.yaw = input.look.x * sensitivity;
    motion.pitch = -input.look.y * sensitivity;
    // Do not snap an existing vertical camera to the pitch limit on mouse capture.
    const float elevation = glm::degrees(std::asin(std::clamp(-axes[2].y, -1.0f, 1.0f)));
    motion.pitch = std::clamp(motion.pitch, std::min(0.0f, -89.0f - elevation),
                              std::max(0.0f, 89.0f - elevation));
    const auto rotated = motion.rotate(axes);
    auto movement = rotated[0] * input.movement.x - rotated[2] * input.movement.z;
    movement.y += input.movement.y;
    glm::vec3 targetVelocity(0.0f);
    if (glm::dot(movement, movement) > 0.0f)
        targetVelocity = glm::normalize(movement) * speed;

    // Integrate exponential damping over the frame, including the distance during acceleration.
    const float weight = 1.0f - std::exp(-flightDamping * deltaTime);
    const glm::vec3 deltaVelocity = (targetVelocity - velocity_) * weight;
    velocity_ += deltaVelocity;
    motion.translation = targetVelocity * deltaTime - deltaVelocity / flightDamping;
    return motion;
}
