#include "StatsPanel.h"
#include "Core/JobSystem.h"

#include <algorithm>
#include <format>
#include <imgui.h>
#include <string>

namespace
{
std::string memory(uint64_t bytes)
{
    if (bytes >= 1024ull * 1024 * 1024)
        return std::format("{:.2f} GiB", bytes / 1073741824.0);
    if (bytes && bytes < 1024 * 1024)
        return std::format("{:.1f} KiB", bytes / 1024.0);
    return std::format("{:.1f} MiB", bytes / 1048576.0);
}

// Group both columns so hovering anywhere on the row reveals the same details.
void stat(const std::string& label, const std::string& value)
{
    const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    const float x = right - ImGui::CalcTextSize(value.c_str()).x;
    ImGui::BeginGroup();
    ImGui::TextUnformatted(label.c_str());
    if (ImGui::GetItemRectSize().x + ImGui::GetStyle().ItemSpacing.x <= x - ImGui::GetCursorPosX())
        ImGui::SameLine(x);
    else
        ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), x));
    ImGui::TextUnformatted(value.c_str());
    ImGui::EndGroup();
}

void detail(const char* label, const std::string& value)
{
    ImGui::TextUnformatted(label);
    ImGui::SameLine(9 * ImGui::GetFontSize());
    ImGui::TextUnformatted(value.c_str());
}
} // namespace

void StatsPanel::draw(const FrameProfile& frame, const JobSystem& jobSystem, float uiScale)
{
    // Keep timing breakdowns and resource counts from the same completed frame.
    if (ImGui::GetTime() >= nextProfileUpdate_ || profile_.cpuMs() == 0.0)
    {
        profile_ = frame;
        nextProfileUpdate_ = ImGui::GetTime() + 0.25;
    }
    const auto& p = profile_;
    const float width = ImGui::GetWindowWidth() / uiScale;
    ImGui::PushFont(nullptr, std::clamp(width / 15.5f, 12.0f, 15.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4 * uiScale, 2 * uiScale));
    const auto time = [](double ms)
    {
        return std::format("{:.2f} ms", ms);
    };
    const float fps = std::max(ImGui::GetIO().Framerate, 0.001f);
    stat(std::format("{:.0f} FPS", fps), time(1000.0 / fps));
    stat("CPU", time(p.cpuMs()));
    if (ImGui::BeginItemTooltip())
    {
        detail("Animation", time(p.scene.animationMs));
        detail("Transforms", time(p.scene.transformMs));
        detail("Scene Build", time(p.scene.extractionMs));
        detail("Prepare", time(p.prepareMs));
        detail("  Renderables", time(p.renderableMs));
        detail("  Shadows", time(p.shadowMs));
        detail("  Draw Queue", time(p.queueMs));
        detail("Record", time(p.recordMs));
        detail("Submit", time(p.submitMs));
        ImGui::Separator();
        detail("Fence wait", time(p.fenceMs));
        detail("Acquire", time(p.acquireMs));
        detail("Present", time(p.presentMs));
        const auto jobs = jobSystem.stats();
        detail("Workers", std::format("{} / {} busy", jobs.frame.active + jobs.background.active,
                                      jobs.workers));
        ImGui::EndTooltip();
    }
    stat("GPU", p.passCount ? time(p.gpuMs) : "N/A");
    if (p.passCount && ImGui::BeginItemTooltip())
    {
        for (uint32_t i = 0; i < p.passCount; ++i)
            detail(p.passes[i].name, time(p.passes[i].ms));
        ImGui::EndTooltip();
    }

    ImGui::Separator();
    stat("Draws", std::to_string(p.meshDraws));
    if (ImGui::BeginItemTooltip())
    {
        detail("Visible", std::to_string(p.visible));
        detail("Culled", std::to_string(p.culled));
        ImGui::EndTooltip();
    }
    stat("Triangles", std::to_string(p.triangles));
    stat("Lights", std::to_string(p.localLights));

    ImGui::Separator();
    const auto& m = p.memory;
    stat("Memory", memory(m.used));
    if (ImGui::BeginItemTooltip())
    {
        detail("Reserved", memory(m.reserved));
        if (m.budget)
        {
            detail("GPU Usage", memory(m.deviceUsage));
            detail("GPU Budget", memory(m.budget));
        }
        ImGui::EndTooltip();
    }
    stat("Assets", memory(p.modelBufferBytes + p.modelTextureBytes));
    if (ImGui::BeginItemTooltip())
    {
        detail("Models", std::to_string(p.models));
        detail("Instances", std::to_string(p.instances));
        detail("Buffers", memory(p.modelBufferBytes));
        detail("Textures", memory(p.modelTextureBytes));
        ImGui::EndTooltip();
    }
    ImGui::PopStyleVar();
    ImGui::PopFont();
}
