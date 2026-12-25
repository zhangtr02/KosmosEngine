#pragma once

#include <imgui.h>

struct PanelRect
{
    ImVec2 origin, size;
};

struct EditorLayout
{
    PanelRect scene, stats, viewport, assets, details;
};

EditorLayout panelLayout(ImVec2 display, float scale);
bool beginPanel(const char* title, const PanelRect& rect, ImGuiWindowFlags flags = 0);
