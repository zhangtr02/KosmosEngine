#pragma once

#include <algorithm>
#include <imgui.h>
#include <type_traits>

namespace PropertyWidgets
{
struct Property
{
    const char* label;
    const char* description;
};

template <typename T> struct NumericProperty
{
    Property text;
    T minimum;
    T maximum;
    float dragSpeed;
    const char* format;
    const char* zeroLabel = nullptr;
    ImGuiSliderFlags flags = ImGuiSliderFlags_None;
};

inline void drawPropertyTooltip(const Property& property, bool numeric = false)
{
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled))
        return;
    const bool disabled = ImGui::GetItemFlags() & ImGuiItemFlags_Disabled;
    if (ImGui::BeginTooltip())
    {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32.0f);
        ImGui::TextUnformatted(property.description);
        if (numeric && !disabled)
            ImGui::TextDisabled("Drag or Ctrl-click to edit.");
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

inline void drawPropertyLabel(const Property& property, float fieldWidth, bool numeric = false)
{
    const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
    const float available = ImGui::GetContentRegionAvail().x;
    const float labelWidth = ImGui::CalcTextSize(property.label).x;
    const float column =
        std::max(labelWidth + gap, std::min(available * 0.46f, 8 * ImGui::GetFontSize()));
    const bool fitsOnOneLine = column + fieldWidth <= available;
    const float fieldX = ImGui::GetCursorPosX() + column;
    if (fitsOnOneLine)
        ImGui::AlignTextToFramePadding();
    ImGui::TextWrapped("%s", property.label);
    drawPropertyTooltip(property, numeric);
    if (fitsOnOneLine)
        ImGui::SameLine(fieldX);
    ImGui::SetNextItemWidth(-1.0f);
}

template <typename T>
bool drawNumber(const NumericProperty<T>& property, T& value, int components = 1)
{
    static_assert(std::is_same_v<T, float> || std::is_same_v<T, int>);
    constexpr auto type = std::is_same_v<T, float> ? ImGuiDataType_Float : ImGuiDataType_S32;
    drawPropertyLabel(property.text, ImGui::GetFontSize() * 5.5f * float(components), true);
    ImGui::PushID(property.text.label);
    const char* format = property.zeroLabel && value == T{} ? property.zeroLabel : property.format;
    const bool changed = ImGui::DragScalarN("##Value", type, &value, components, property.dragSpeed,
                                            &property.minimum, &property.maximum, format,
                                            ImGuiSliderFlags_ClampOnInput | property.flags);
    drawPropertyTooltip(property.text, true);
    ImGui::PopID();
    return changed;
}

inline void drawPropertyCheckbox(const Property& property, bool& value)
{
    const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::PushID(property.label);
    ImGui::Checkbox("##Enabled", &value);
    drawPropertyTooltip(property);
    ImGui::SameLine(0.0f, gap);
    ImGui::AlignTextToFramePadding();
    ImGui::TextWrapped("%s", property.label);
    if (ImGui::IsItemClicked())
        value = !value;
    drawPropertyTooltip(property);
    ImGui::PopID();
}

inline bool beginPropertyCombo(const Property& property, const char* id, const char* preview,
                               float trailingWidth = 0.0f)
{
    drawPropertyLabel(property, ImGui::GetFontSize() * 6.0f + trailingWidth);
    if (trailingWidth > 0)
        ImGui::SetNextItemWidth(-trailingWidth);
    const bool open = ImGui::BeginCombo(id, preview);
    if (!open)
        drawPropertyTooltip(property);
    return open;
}

inline bool drawPropertyButton(const Property& property)
{
    const bool clicked = ImGui::Button(property.label);
    drawPropertyTooltip(property);
    return clicked;
}
} // namespace PropertyWidgets
