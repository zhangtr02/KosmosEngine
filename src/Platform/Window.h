#pragma once

#include <glm/vec2.hpp>

struct GLFWwindow;

struct WindowSettings
{
    const char* title;
    int width = 1280;
    int height = 720;
    bool visible = true;
};

class Window
{
  public:
    explicit Window(const WindowSettings& settings);
    ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    void pollEvents();
    void waitEvents(double timeout = 0);
    bool shouldClose() const;
    void cancelClose();
    bool minimized() const;
    void restore();
    void setTitle(const char* title);
    void setMinimumSize(int width, int height);
    glm::uvec2 framebufferSize() const;
    float contentScale() const;
    GLFWwindow* nativeHandle() const { return handle_; }

  private:
    GLFWwindow* handle_;
};
