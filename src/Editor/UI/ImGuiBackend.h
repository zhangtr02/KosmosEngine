#pragma once

#include "Renderer/Renderer.h"

class ImGuiBackend
{
  public:
    ImGuiBackend(GLFWwindow* window, Renderer& renderer);
    ~ImGuiBackend();
    ImGuiBackend(const ImGuiBackend&) = delete;
    ImGuiBackend& operator=(const ImGuiBackend&) = delete;
    float beginFrame(bool mouseCaptured);
    void render(VkCommandBuffer command);

  private:
    void syncOverlay();
    void destroyOverlay();
    static void loadFonts();
    float updateStyle();
    GLFWwindow* window_;
    Renderer& renderer_;
    OverlayTarget overlay_{};
    float appliedScale_ = 0.0f;
};
