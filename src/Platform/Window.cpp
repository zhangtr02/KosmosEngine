#include "Window.h"
#include <GLFW/glfw3.h>
#include <iostream>
#include <stdexcept>

namespace
{
struct Glfw
{
    Glfw()
    {
        glfwSetErrorCallback(
            [](int code, const char* message)
            {
                std::cerr << "[GLFW " << code << "] " << message << '\n';
            });
        if (!glfwInit())
            throw std::runtime_error("Initialize GLFW");
    }

    ~Glfw() { glfwTerminate(); }
};
} // namespace

Window::Window(const WindowSettings& settings)
{
    static Glfw glfw;
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_TRUE);
    glfwWindowHint(GLFW_VISIBLE, settings.visible);
    handle_ = glfwCreateWindow(settings.width, settings.height, settings.title, nullptr, nullptr);
    if (!handle_)
        throw std::runtime_error("Create window");
}

Window::~Window() { glfwDestroyWindow(handle_); }

void Window::pollEvents() { glfwPollEvents(); }

void Window::waitEvents(double timeout)
{
    if (timeout > 0)
        glfwWaitEventsTimeout(timeout);
    else
        glfwWaitEvents();
}

bool Window::shouldClose() const { return glfwWindowShouldClose(handle_); }

void Window::cancelClose() { glfwSetWindowShouldClose(handle_, false); }

bool Window::minimized() const
{
    const auto size = framebufferSize();
    return !size.x || !size.y || glfwGetWindowAttrib(handle_, GLFW_ICONIFIED);
}

void Window::restore() { glfwRestoreWindow(handle_); }

void Window::setTitle(const char* title) { glfwSetWindowTitle(handle_, title); }

void Window::setMinimumSize(int width, int height)
{
    glfwSetWindowSizeLimits(handle_, width, height, GLFW_DONT_CARE, GLFW_DONT_CARE);
}

glm::uvec2 Window::framebufferSize() const
{
    int width, height;
    glfwGetFramebufferSize(handle_, &width, &height);
    return {width, height};
}

float Window::contentScale() const
{
    float scale;
    glfwGetWindowContentScale(handle_, &scale, nullptr);
    return scale;
}
