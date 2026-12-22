#pragma once

#include "Scene/SceneRenderSettings.h"
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

struct GLFWwindow;

class EditorCamera
{
  public:
    EditorCamera();
    CameraPose pose() const { return {position_, yaw_, pitch_, nearPlane_}; }
    void setPose(const CameraPose& pose);
    void frameModel(glm::vec3 center, float radius, float aspect, float verticalFovDegrees);
    void update(GLFWwindow* window, float deltaTime, float navigationDistance, float panPixelScale,
                float wheel, bool captureMouse, bool captureKeyboard);
    glm::mat4 view() const;
    glm::vec3 position() const { return position_; }
    float nearPlane() const { return nearPlane_; }
    bool navigating() const { return navigation_ != Navigation::None; }

  private:
    enum class Navigation
    {
        None,
        Look,
        Pan
    };

    glm::vec3 forward() const;

    glm::vec3 position_{2.0f, 2.0f, 3.0f};
    float yaw_{};
    float pitch_{};
    float nearPlane_ = 0.05f;
    float speedStep_ = 0.0f;
    glm::vec3 velocity_{0.0f};
    double cursorX_{};
    double cursorY_{};
    Navigation navigation_ = Navigation::None;
};
