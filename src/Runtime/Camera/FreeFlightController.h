#pragma once

#include "Core/Rendering/CameraSettings.h"
#include <glm/mat3x3.hpp>
#include <glm/vec2.hpp>

class Input;
class Scene;
struct Entity;

struct FlightInput
{
    // Right, world up, forward.
    glm::vec3 movement{};
    glm::vec2 look{};
    bool boost = false;

    static FlightInput from(const Input& input);
};

// Translation is in world space. Yaw turns around world Y, pitch around camera X.
struct FlightMotion
{
    glm::vec3 translation{0};
    float yaw = 0;
    float pitch = 0;

    bool turning() const { return yaw != 0 || pitch != 0; }
    glm::mat3 rotate(const glm::mat3& axes) const;
    bool apply(Scene& scene, Entity camera, const CameraView& view) const;
};

class FreeFlightController
{
  public:
    FlightMotion update(const FlightInput& input, const CameraView& view, float deltaTime,
                        float speed, float sensitivity);
    void stop() { velocity_ = {}; }

  private:
    glm::vec3 velocity_{};
};
