#include "EditorWidgets.h"

namespace EditorWidgets
{
float iconButtonWidth() { return ImGui::GetFrameHeight() * 1.15f; }

bool iconButton(const char* icon, const char* tooltip, IconButtonStyle style)
{
    ImGui::BeginDisabled(!style.enabled);
    const auto background = style.selected ? ImGui::GetStyleColorVec4(ImGuiCol_Header) : ImVec4();
    ImGui::PushStyleColor(ImGuiCol_Button, background);
    const auto text =
        ImGui::GetStyleColorVec4(style.enabled ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    ImGui::PushStyleColor(ImGuiCol_Text, style.enabled && style.tint
                                             ? ImGui::ColorConvertU32ToFloat4(style.tint)
                                             : text);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {0, ImGui::GetStyle().FramePadding.y});
    const bool clicked = ImGui::Button(icon, {iconButtonWidth(), ImGui::GetFrameHeight()});
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_ForTooltip))
        ImGui::SetTooltip("%s", tooltip);
    return clicked;
}

bool drawMarker(ImDrawList& draw, ImVec2 center, const char* icon, bool selected, bool acceptsInput)
{
    const float radius = ImGui::GetFrameHeight() * 0.5f;
    const auto mouse = ImGui::GetMousePos();
    const float dx = mouse.x - center.x, dy = mouse.y - center.y;
    const bool hovered = acceptsInput && dx * dx + dy * dy <= radius * radius;
    const auto color = selected ? IM_COL32(255, 197, 72, 255) : IM_COL32_WHITE;
    draw.AddCircleFilled(center, radius, IM_COL32(20, 24, 32, 235));
    if (hovered || selected)
        draw.AddCircle(center, radius, color, 0, radius * 0.13f);
    const auto size = ImGui::CalcTextSize(icon);
    draw.AddText({center.x - size.x * 0.5f, center.y - size.y * 0.5f}, color, icon);
    if (hovered)
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    return hovered;
}
} // namespace EditorWidgets
