#include "NotificationView.h"
#include "Editor/EditorWidgets.h"
#include "Editor/Icons.h"
#include "NotificationManager.h"

#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <ranges>

namespace
{
struct Badge
{
    const char* icon;
    ImU32 color;
};

Badge badge(NotificationType type)
{
    switch (type)
    {
    case NotificationType::Success:
        return {Icons::Success, IM_COL32(83, 207, 123, 255)};
    case NotificationType::Warning:
        return {Icons::Warning, IM_COL32(255, 197, 72, 255)};
    case NotificationType::Error:
        return {Icons::Error, IM_COL32(247, 108, 108, 255)};
    case NotificationType::Progress:
        return {Icons::Progress, ImGui::GetColorU32(ImGuiCol_CheckMark)};
    default:
        return {Icons::Info, ImGui::GetColorU32(ImGuiCol_CheckMark)};
    }
}

void drawBadge(NotificationType type)
{
    const auto [icon, color] = badge(type);
    auto& draw = *ImGui::GetWindowDrawList();
    const auto start = draw.VtxBuffer.Size;
    const auto pos = ImGui::GetCursorScreenPos();
    const auto size = ImGui::CalcTextSize(icon);
    const float height = ImGui::GetFrameHeight();
    draw.AddText({pos.x, pos.y + (height - size.y) * 0.5f}, color, icon);
    if (type == NotificationType::Progress)
    {
        // Rotate just the loader glyph around its center.
        const float angle = static_cast<float>(ImGui::GetTime()) * 5.0f;
        const float c = std::cos(angle), s = std::sin(angle);
        const ImVec2 center{pos.x + size.x * 0.5f, pos.y + height * 0.5f};
        for (int i = start; i < draw.VtxBuffer.Size; ++i)
        {
            auto& p = draw.VtxBuffer[i].pos;
            const float x = p.x - center.x, y = p.y - center.y;
            p = {center.x + c * x - s * y, center.y + s * x + c * y};
        }
    }
    ImGui::Dummy({size.x, height});
}

bool drawCard(const Notification& item, const std::string& window, ImVec2 corner, float width,
              float& height)
{
    const auto& style = ImGui::GetStyle();
    const float inner = width - 2 * style.WindowPadding.x;
    const float gap = style.ItemSpacing.y;
    const float detailHeight = ImGui::CalcTextSize(item.detail.c_str(), nullptr, false, inner).y;
    const float visibleHeight = std::min(detailHeight, 5 * ImGui::GetTextLineHeight());
    height = 2 * style.WindowPadding.y + ImGui::GetFrameHeight();
    if (!item.detail.empty())
        height += gap + visibleHeight;
    if (!item.stage.empty())
        height += gap + ImGui::GetTextLineHeight();
    if (corner.y - height < ImGui::GetFrameHeight())
        return false;

    ImGui::SetNextWindowPos(corner, ImGuiCond_Always, {1, 1});
    ImGui::SetNextWindowSize({width, height});
    constexpr auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                           ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing;
    bool clicked = false;
    if (ImGui::Begin(window.c_str(), nullptr, flags))
    {
        ImGui::PushID(static_cast<int>(item.id));
        drawBadge(item.type);
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(item.title.c_str());
        const float right = width - style.WindowPadding.x;
        if (item.cancel)
        {
            ImGui::SameLine(right - ImGui::CalcTextSize("Cancel").x - 2 * style.FramePadding.x);
            clicked = ImGui::Button("Cancel");
        }
        else if (item.type != NotificationType::Progress)
        {
            ImGui::SameLine(right - EditorWidgets::iconButtonWidth());
            clicked = EditorWidgets::iconButton(Icons::Close, "Dismiss");
        }
        if (detailHeight > visibleHeight)
        {
            if (ImGui::BeginChild("Details", {0, visibleHeight}))
                ImGui::TextWrapped("%s", item.detail.c_str());
            ImGui::EndChild();
        }
        else if (!item.detail.empty())
            ImGui::TextWrapped("%s", item.detail.c_str());
        if (!item.stage.empty())
            ImGui::TextDisabled("%s", item.stage.c_str());
        ImGui::PopID();
    }
    ImGui::End();
    return clicked;
}
} // namespace

void NotificationView::draw(NotificationManager& notifications, float scale)
{
    if (notifications.items().empty())
        return;
    const auto display = ImGui::GetIO().DisplaySize;
    const float margin = 10 * scale;
    ImVec2 corner{display.x - margin, display.y - margin};
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.045f, 0.058f, 0.077f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.15f, 0.21f, 0.30f, 1.0f));

    // Reserve the bottom slots for active jobs so Cancel stays accessible.
    int slot = 0;
    NotificationId cancel = 0, dismiss = 0;
    for (bool progress : {true, false})
    {
        for (const auto& item : notifications.items() | std::views::reverse)
        {
            if (slot == 4)
                break;
            if ((item.type == NotificationType::Progress) != progress)
                continue;
            float height;
            if (drawCard(item, "##Notification" + std::to_string(slot), corner, 300 * scale,
                         height))
            {
                if (item.cancel)
                    cancel = item.id;
                else
                    dismiss = item.id;
            }
            corner.y -= height + 6 * scale;
            ++slot;
        }
    }
    ImGui::PopStyleColor(2);
    if (cancel)
        notifications.requestCancel(cancel);
    if (dismiss)
        notifications.dismiss(dismiss);
}
