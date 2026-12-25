#include "EditorLayout.h"
#include <algorithm>
#include <cmath>

EditorLayout panelLayout(ImVec2 display, float scale)
{
    const float gap = std::floor(5.0f * scale);
    const float top = ImGui::GetFrameHeight() + gap;
    const float height = std::max(display.y - top - gap, 1.0f);
    const float left =
        std::min(std::clamp(display.x * 0.19f, 190 * scale, 300 * scale), display.x * 0.23f);
    const float right =
        std::min(std::clamp(display.x * 0.24f, 240 * scale, 360 * scale), display.x * 0.32f);
    const float bottom = std::clamp(height * 0.23f, 108 * scale, 230 * scale);
    const float viewWidth = std::max(display.x - left - right - 4 * gap, 1.0f);
    const float viewHeight = std::max(height - bottom - gap, 1.0f);
    // On narrow windows, extend Assets under the left column to fit the actions and search.
    const bool narrow = viewWidth < 28 * ImGui::GetFontSize();
    const float leftHeight = narrow ? viewHeight : height;
    const float stats = std::min(leftHeight * 0.53f, 208 * scale);
    const float assetX = narrow ? gap : left + 2 * gap;
    const float detailsX = display.x - right - gap;
    return {
        {{gap, top}, {left, std::max(leftHeight - stats - gap, 1.0f)}},
        {{gap, top + leftHeight - stats}, {left, stats}},
        {{left + 2 * gap, top}, {viewWidth, viewHeight}},
        {{assetX, top + viewHeight + gap}, {std::max(detailsX - assetX - gap, 1.0f), bottom}},
        {{detailsX, top}, {right, height}},
    };
}

bool beginPanel(const char* title, const PanelRect& rect, ImGuiWindowFlags flags)
{
    ImGui::SetNextWindowPos(rect.origin);
    ImGui::SetNextWindowSize(rect.size);
    return ImGui::Begin(title, nullptr,
                        flags | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                            ImGuiWindowFlags_NoBringToFrontOnFocus);
}
