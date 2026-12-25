#include "Editor/Editor.h"

#include "PropertyWidgets.h"
#include <algorithm>
#include <format>
#include <imgui.h>

using namespace PropertyWidgets;

void Editor::drawPerformancePanel()
{
    // Keep a single completed frame on screen long enough to read its breakdown.
    if (ImGui::GetTime() >= nextProfileUpdate_ || profile_.cpuMs() == 0.0)
    {
        profile_ = renderer_.lastFrame();
        nextProfileUpdate_ = ImGui::GetTime() + 0.25;
    }
    const float width = ImGui::GetWindowWidth() / appliedScale_;
    ImGui::PushFont(nullptr, std::clamp(width / 15.5f, 12.0f, 15.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4 * appliedScale_, 2 * appliedScale_));
    const bool compact = width < 150.0f;
    const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    const auto value = [right](const std::string& text)
    {
        const float x = right - ImGui::CalcTextSize(text.c_str()).x;
        ImGui::SameLine();
        if (ImGui::GetCursorPosX() > x)
            ImGui::NewLine();
        ImGui::SetCursorPosX(x);
        ImGui::TextUnformatted(text.c_str());
    };
    const auto row = [&](const char* label, double ms)
    {
        ImGui::TextDisabled("%s", label);
        value(std::format("{:.2f}", ms));
    };
    const auto total = [compact](double ms)
    {
        return compact ? std::format("{:.1f}", ms) : std::format("{:.2f} ms", ms);
    };
    const float fps = std::max(ImGui::GetIO().Framerate, 0.001f);
    ImGui::Text("%.0f FPS", fps);
    value(compact ? std::format("{:.0f} ms", 1000.0f / fps) : total(1000.0f / fps));
    drawPropertyTooltip({"Frame", "Average frame time. Timings below sample one frame at 4 Hz."});
    ImGui::Separator();
    constexpr auto flags = ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanLabelWidth;
    const bool cpu = ImGui::TreeNodeEx("CPU", flags);
    drawPropertyTooltip({"CPU", "Render work only. Excludes editor updates, fence wait, "
                                "acquire and present."});
    value(total(profile_.cpuMs()));
    if (cpu)
    {
        row("Prepare", profile_.prepareMs);
        row("Record", profile_.recordMs);
        row("Submit", profile_.submitMs);
        ImGui::Separator();
        row("Fence Wait", profile_.fenceMs);
        row("Acquire", profile_.acquireMs);
        row("Present", profile_.presentMs);
    }
    const bool gpu = ImGui::TreeNodeEx("GPU", flags | ImGuiTreeNodeFlags_DefaultOpen);
    drawPropertyTooltip({"GPU", "Executed frame graph passes. Post-process includes UI."});
    value(profile_.passCount ? total(profile_.gpuMs) : "N/A");
    if (gpu)
        for (uint32_t i = 0; i < profile_.passCount; ++i)
            row(profile_.passes[i].name, profile_.passes[i].ms);

    const auto count = [&](const char* label, uint64_t n)
    {
        ImGui::TextDisabled("%s", label);
        value(std::to_string(n));
    };
    const bool showGeometry = ImGui::TreeNodeEx("Geometry", flags);
    drawPropertyTooltip({"Geometry",
                         "Visibility counts camera draws. Mesh draws count submissions, "
                         "including one per indirect batch. Triangles include repeated passes."});
    if (showGeometry)
    {
        count("Visible", profile_.visible);
        count("Culled", profile_.culled);
        count("Mesh Draws", profile_.meshDraws);
        count("Triangles", profile_.triangles);
    }
    const bool lights = ImGui::TreeNodeEx("Lights", flags);
    drawPropertyTooltip({"Lights", "Point and spot lights only."});
    value(std::to_string(profile_.localLights));
    if (lights)
    {
        count("Clusters", profile_.clusters);
        count("Peak Lights", profile_.clusters ? profile_.maxLightsPerCluster : 0);
    }
    const auto memory = [](VkDeviceSize bytes)
    {
        if (bytes && bytes < 1024 * 1024)
            return std::format("{:.1f} KiB", bytes / 1024.0);
        return std::format("{:.1f} MiB", bytes / 1048576.0);
    };
    const auto& memoryStats = profile_.memory;
    const bool showMemory = ImGui::TreeNodeEx("Memory", flags);
    drawPropertyTooltip({"Memory", "Allocated / reserved by VMA across all memory heaps."});
    value(std::format("{} / {}", memory(memoryStats.used), memory(memoryStats.reserved)));
    if (showMemory)
    {
        count("Allocations", memoryStats.allocations);
        count("Blocks", memoryStats.blocks);
        ImGui::TextDisabled("GPU Budget");
        drawPropertyTooltip({"GPU Budget", "Driver estimate of device-local usage / budget."});
        value(memoryStats.budget ? std::format("{} / {}", memory(memoryStats.deviceUsage),
                                               memory(memoryStats.budget))
                                 : "Unavailable");
    }
    const bool assets = ImGui::TreeNodeEx("Assets", flags);
    drawPropertyTooltip({"Assets", "Model buffer and image allocations, shared by instances."});
    value(memory(profile_.modelBufferBytes + profile_.modelTextureBytes));
    if (assets)
    {
        count("Models", profile_.models);
        count("Instances", profile_.instances);
        ImGui::TextDisabled("Buffers");
        value(memory(profile_.modelBufferBytes));
        ImGui::TextDisabled("Textures");
        value(memory(profile_.modelTextureBytes));
        const auto& geometry = profile_.geometry;
        ImGui::TextDisabled("Geometry");
        drawPropertyTooltip({"Geometry", "Unique geometries / model references."});
        value(std::format("{} / {}", geometry.count, geometry.references));
        const auto& images = profile_.materialTextures;
        ImGui::TextDisabled("Images");
        drawPropertyTooltip(
            {"Images", "Unique material images / model texture slots, including defaults."});
        value(std::format("{} / {}", images.images, images.references));
        ImGui::TextDisabled("Saved");
        drawPropertyTooltip({"Saved", "Buffer and image allocations avoided by sharing."});
        value(memory(geometry.savedBytes + images.savedBytes));
        ImGui::TextDisabled("Sets");
        drawPropertyTooltip(
            {"Sets", "Unique descriptor sets / materials. Excludes bindless tables."});
        value(std::format("{} / {}", profile_.materialSets, profile_.materials));
        count("Samplers", profile_.materialSamplers);
        drawPropertyTooltip(
            {"Samplers", "Material samplers shared for the lifetime of the renderer."});
        const auto& [models, textures] = assetLoader_.lastLoad();
        if (models.hits + models.misses)
        {
            ImGui::TextDisabled("Model DDC");
            drawPropertyTooltip(
                {"Model DDC", "Last load, excluding in-memory reuse and GPU upload."});
            value(std::format("{} hit / {} miss", models.hits, models.misses));
            row("Load (ms)", models.seconds * 1000);
        }
        if (textures.hits || textures.misses || textures.bypassed)
        {
            ImGui::TextDisabled("Texture DDC");
            drawPropertyTooltip(
                {"Texture DDC",
                 "Last load. Native DDS and uncompressed uploads bypass the cache."});
            value(std::format("{} hit / {} miss", textures.hits, textures.misses));
            if (textures.bypassed)
                count("Bypassed", textures.bypassed);
            if (textures.writeFailures)
                count("Write failures", textures.writeFailures);
        }
        const auto& cache = engine_.physicsShapes().stats();
        if (cache.hits + cache.misses)
        {
            ImGui::TextDisabled("Physics DDC");
            drawPropertyTooltip({"Physics DDC", "Disk cache hits and misses in this project."});
            value(std::format("{} hit / {} miss", cache.hits, cache.misses));
            row("Cook (ms)", cache.buildSeconds * 1000);
        }
    }
    ImGui::TextDisabled("Frame Buffers");
    drawPropertyTooltip({"Frame Buffers", "Reusable scene, pose, lighting and culling buffers."});
    value(memory(profile_.frameBufferBytes));
    const bool textures =
        ImGui::TreeNodeEx(width < 220 ? "Targets###Targets" : "Render Targets###Targets", flags);
    drawPropertyTooltip(
        {"Render Targets", "Frame graph targets only. Pool size includes idle images."});
    value(memory(profile_.textures.bytes));
    if (textures)
    {
        count("Logical", profile_.textures.logical);
        count("Physical", profile_.textures.physical);
    }
    ImGui::PopStyleVar();
    ImGui::PopFont();
}
