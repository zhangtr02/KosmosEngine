#include "GlfwInput.h"
#include "Window.h"

#include <GLFW/glfw3.h>

namespace
{
GlfwInput& device(GLFWwindow* window)
{
    return *static_cast<GlfwInput*>(glfwGetWindowUserPointer(window));
}

Key mapKey(int key)
{
    if (key >= GLFW_KEY_A && key <= GLFW_KEY_Z)
        return static_cast<Key>(key - GLFW_KEY_A);
    switch (key)
    {
    case GLFW_KEY_SPACE:
        return Key::Space;
    case GLFW_KEY_ESCAPE:
        return Key::Escape;
    case GLFW_KEY_TAB:
        return Key::Tab;
    case GLFW_KEY_ENTER:
        return Key::Enter;
    case GLFW_KEY_LEFT:
        return Key::Left;
    case GLFW_KEY_RIGHT:
        return Key::Right;
    case GLFW_KEY_UP:
        return Key::Up;
    case GLFW_KEY_DOWN:
        return Key::Down;
    case GLFW_KEY_LEFT_SHIFT:
        return Key::LeftShift;
    case GLFW_KEY_RIGHT_SHIFT:
        return Key::RightShift;
    case GLFW_KEY_LEFT_CONTROL:
        return Key::LeftControl;
    case GLFW_KEY_RIGHT_CONTROL:
        return Key::RightControl;
    case GLFW_KEY_LEFT_ALT:
        return Key::LeftAlt;
    case GLFW_KEY_RIGHT_ALT:
        return Key::RightAlt;

    default:
        return Key::Count;
    }
}

glm::dvec2 cursorPosition(GLFWwindow* window)
{
    glm::dvec2 position;
    glfwGetCursorPos(window, &position.x, &position.y);
    return position;
}
} // namespace

GlfwInput::GlfwInput(Window& window) : window_(window.nativeHandle())
{
    glfwSetWindowUserPointer(window_, this);
    focus(glfwGetWindowAttrib(window_, GLFW_FOCUSED) != 0);
    glfwSetWindowFocusCallback(window_,
                               [](GLFWwindow* w, int active)
                               {
                                   device(w).focus(active != 0);
                               });
    glfwSetKeyCallback(window_,
                       [](GLFWwindow* w, int code, int, int action, int)
                       {
                           auto& input = device(w);
                           const auto key = mapKey(code);
                           if (input.focused_ && key != Key::Count && action != GLFW_REPEAT)
                               input.pending_.setDown(key, action == GLFW_PRESS);
                       });
    glfwSetMouseButtonCallback(window_,
                               [](GLFWwindow* w, int button, int action, int)
                               {
                                   auto& input = device(w);
                                   if (input.focused_ && button >= GLFW_MOUSE_BUTTON_LEFT &&
                                       button <= GLFW_MOUSE_BUTTON_MIDDLE)
                                       input.pending_.setDown(static_cast<MouseButton>(button),
                                                              action == GLFW_PRESS);
                               });
    glfwSetCursorPosCallback(window_,
                             [](GLFWwindow* w, double x, double y)
                             {
                                 device(w).cursor_ = {x, y};
                             });
    glfwSetScrollCallback(window_,
                          [](GLFWwindow* w, double x, double y)
                          {
                              auto& input = device(w);
                              if (input.focused_)
                                  input.pending_.scroll({float(x), float(y)});
                          });
}

GlfwInput::~GlfwInput()
{
    capture(false);
    glfwSetKeyCallback(window_, nullptr);
    glfwSetMouseButtonCallback(window_, nullptr);
    glfwSetCursorPosCallback(window_, nullptr);
    glfwSetScrollCallback(window_, nullptr);
    glfwSetWindowFocusCallback(window_, nullptr);
    glfwSetWindowUserPointer(window_, nullptr);
}

void GlfwInput::focus(bool active)
{
    focused_ = active;
    if (!active)
        capture(false);
    pending_ = {};
    previousCursor_ = cursor_ = cursorPosition(window_);
}

void GlfwInput::capture(bool enabled)
{
    if (enabled == captured_ || (enabled && !focused_))
        return;
    captured_ = enabled;
    glfwSetInputMode(window_, GLFW_CURSOR, enabled ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
    // Cursor locking changes the coordinate space. Never interpret that warp as motion.
    previousCursor_ = cursor_ = cursorPosition(window_);
}

Input GlfwInput::sample()
{
    const auto delta = focused_ ? glm::vec2(cursor_ - previousCursor_) : glm::vec2(0);
    pending_.setMouse(glm::vec2(cursor_), delta);
    previousCursor_ = cursor_;
    const auto frame = pending_;
    pending_.clearTransient();
    return frame;
}
