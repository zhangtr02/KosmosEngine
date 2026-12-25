#include "Assets/AssetPath.h"
#include "Core/SystemPaths.h"
#include "ImGuiBackend.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <stdexcept>

constexpr float fontSize = 14.0f;

void ImGuiBackend::loadFonts()
{
    auto& atlas = *ImGui::GetIO().Fonts;
    ImFontConfig text;
    text.SizePixels = fontSize;
    text.PixelSnapH = true;
    atlas.AddFontDefaultVector(&text);

    // Lucide uses the entire em square above the baseline. Align it with the text line.
    ImFontConfig icons;
    icons.MergeMode = true;
    icons.GlyphOffset.y = 4.0f;
    const auto font = pathUtf8(executableDirectory() / "assets/lucide.ttf");
    if (!atlas.AddFontFromFileTTF(font.c_str(), 16.0f, &icons))
        throw std::runtime_error("Load Lucide icon font");
}

float ImGuiBackend::updateStyle()
{
    float scale = 1.0f;
    glfwGetWindowContentScale(window_, &scale, nullptr);
    // Keep the minimum window usable on high-DPI monitors.
    const auto display = ImGui::GetIO().DisplaySize;
    const float fit = std::min(display.x / 840.0f, display.y / 480.0f);
    // Use discrete font sizes while resizing.
    scale = std::clamp(scale, 1.0f, std::max(1.0f, std::floor(fit * 8) / 8));
    if (scale == appliedScale_)
        return scale;

    ImGuiStyle style;
    ImGui::StyleColorsDark(&style);
    style.FontSizeBase = fontSize;
    style.FontScaleDpi = scale;
    style.WindowPadding = {8.0f, 6.0f};
    style.FramePadding = {6.0f, 4.0f};
    style.ItemSpacing = {6.0f, 5.0f};
    style.WindowRounding = 3.0f;
    style.FrameRounding = 3.0f;
    style.Colors[ImGuiCol_WindowBg] = {0.019f, 0.022f, 0.029f, 1.0f};
    style.Colors[ImGuiCol_TitleBg] = {0.030f, 0.036f, 0.048f, 1.0f};
    style.Colors[ImGuiCol_TitleBgActive] = style.Colors[ImGuiCol_TitleBg];
    style.Colors[ImGuiCol_MenuBarBg] = style.Colors[ImGuiCol_TitleBg];
    style.Colors[ImGuiCol_PopupBg] = style.Colors[ImGuiCol_TitleBg];
    style.Colors[ImGuiCol_Border] = {0.055f, 0.065f, 0.085f, 1.0f};
    style.Colors[ImGuiCol_FrameBg] = {0.034f, 0.044f, 0.060f, 1.0f};
    style.Colors[ImGuiCol_Button] = {0.052f, 0.073f, 0.105f, 1.0f};
    style.Colors[ImGuiCol_Header] = {0.037f, 0.105f, 0.207f, 1.0f};
    style.Colors[ImGuiCol_TabSelected] = style.Colors[ImGuiCol_Header];
    style.Colors[ImGuiCol_Tab] = style.Colors[ImGuiCol_TitleBg];
    style.Colors[ImGuiCol_TabDimmed] = style.Colors[ImGuiCol_Tab];
    style.Colors[ImGuiCol_TabDimmedSelected] = style.Colors[ImGuiCol_TabSelected];
    style.ScaleAllSizes(scale);
    ImGui::GetStyle() = style;
    appliedScale_ = scale;
    return scale;
}
