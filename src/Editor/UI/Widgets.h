#pragma once

#include <imgui.h>

namespace EditorWidgets
{
struct IconButtonStyle
{
    bool enabled = true;
    bool selected = false;
    ImU32 tint = 0;
};

float iconButtonWidth();
bool iconButton(const char* icon, const char* tooltip, IconButtonStyle style = {});
bool drawMarker(ImDrawList& draw, ImVec2 center, const char* icon, bool selected,
                bool acceptsInput);
} // namespace EditorWidgets
