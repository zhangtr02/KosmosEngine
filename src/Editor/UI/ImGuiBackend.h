#pragma once

#include "Renderer/Vulkan/VulkanOverlay.h"

class Window;

class ImGuiBackend
{
  public:
    ImGuiBackend(Window& window, VulkanOverlay& target);
    ~ImGuiBackend();
    ImGuiBackend(const ImGuiBackend&) = delete;
    ImGuiBackend& operator=(const ImGuiBackend&) = delete;
    float beginFrame(bool mouseCaptured);

  private:
    void syncOverlay();
    void destroyOverlay();
    static void loadFonts();
    float updateStyle();
    Window& window_;
    VulkanOverlay& target_;
    VkFormat format_{};
    uint32_t imageCount_{};
    float appliedScale_ = 0.0f;
};
