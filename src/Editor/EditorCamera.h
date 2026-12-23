#pragma once

#include "Scene/EditorCameraState.h"
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

struct FlightMotion;

class EditorCamera
{
  public:
    EditorCamera();
    CameraSettings settings;
    EditorCameraState state() const
    {
        return {EditorCameraState::Pose{position_, yaw_, pitch_}, settings};
    }
    void restore(const EditorCameraState& state);
    void frameModel(glm::vec3 center, float radius, float aspect);
    void move(const FlightMotion& motion);
    glm::mat4 view() const;
    CameraView cameraView() const { return {view(), position_, settings}; }

  private:
    glm::vec3 forward() const;

    glm::vec3 position_{2.0f, 2.0f, 3.0f};
    float yaw_{};
    float pitch_{};
};
