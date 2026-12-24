#include "Application.h"

#include <GLFW/glfw3.h>
#include <algorithm>
#include <stdexcept>

Application::Application()
{
    glfwSetErrorCallback(
        [](int code, const char* message)
        {
            std::cerr << "[GLFW " << code << "] " << message << '\n';
        });
    if (!glfwInit())
        throw std::runtime_error("Initialize GLFW");
}

// GLFW destroys the window after the client and Vulkan resources are gone.
Application::~Application() { glfwTerminate(); }

GLFWwindow* Application::createWindow(const char* title)
{
    if (!glfwVulkanSupported())
        throw std::runtime_error("Vulkan loader or driver is unavailable.");
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_TRUE);
    auto* window = glfwCreateWindow(1280, 720, title, nullptr, nullptr);
    if (!window)
        throw std::runtime_error("Create window");
    return window;
}

float Application::nextFrame()
{
    glfwPollEvents();
    const double now = glfwGetTime();
    // Exclude startup and limit movement after long stalls.
    const double delta = previousTime_ ? std::min(now - previousTime_, 0.1) : 0.0;
    previousTime_ = now;
    return static_cast<float>(delta);
}
