#pragma once

#include "Core/CameraSettings.h"
#include <glm/mat3x3.hpp>

struct GLFWwindow;

// Translation is in world space. Yaw turns around world Y, pitch around camera X.
struct FlightMotion
{
    glm::vec3 translation{0};
    float yaw = 0;
    float pitch = 0;

    bool turning() const { return yaw != 0 || pitch != 0; }
    glm::mat3 rotate(const glm::mat3& axes) const;
};

// Owns the viewport's input capture and inertia, never the camera pose.
class FreeFlightController
{
  public:
    FlightMotion update(GLFWwindow* window, const CameraView& view, float deltaTime, float distance,
                        float viewportHeight, float wheel, bool allowKeyboard);
    bool navigating() const { return mode_ != Mode::Idle; }
    void stop(GLFWwindow* window);

  private:
    enum class Mode
    {
        Idle,
        Look,
        Pan
    };
    Mode mode_ = Mode::Idle;
    float speedStep_ = 0;
    glm::vec3 velocity_{0};
    double cursorX_ = 0, cursorY_ = 0;
    bool waitForRelease_ = false;
};
