#pragma once

#include "Input/Input.h"

struct GLFWwindow;
class Window;

// Install before ImGui so its backend chains these callbacks.
class GlfwInput
{
  public:
    explicit GlfwInput(Window& window);
    ~GlfwInput();
    GlfwInput(const GlfwInput&) = delete;
    GlfwInput& operator=(const GlfwInput&) = delete;
    Input sample();
    void reset() { pending_ = {}; }
    void capture(bool enabled);
    bool captured() const { return captured_; }
    bool focused() const { return focused_; }

  private:
    void focus(bool active);
    GLFWwindow* window_;
    Input pending_;
    glm::dvec2 cursor_{}, previousCursor_{};
    bool captured_ = false;
    bool focused_ = false;
};
