#include "Inspector.h"
#include "Renderer/Renderer.h"

#include "Editor/UI/PropertyWidgets.h"
#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <limits>

using namespace PropertyWidgets;

void Inspector::drawRenderingSettings(CameraSettings& camera, bool preview)
{
    auto& settings = editing_.scene().rendering;
    const auto before = settings;
    const bool showEditorCamera = !preview;
    if (showEditorCamera)
    {
        ImGui::SeparatorText("Editor Camera");
        if (drawCameraSettings(camera, false))
            editing_.markModified();
    }
    ImGui::SeparatorText("White Balance");
    // Commit once when editing ends so dragging does not rebuild the CPU LUT every frame.
    int temperature = pendingTemperature_.value_or(
        static_cast<int>(std::round(settings.whiteBalance.temperature * 100.0f)));
    if (drawNumber(
            {{"Temperature", "Cooler to warmer. Applies on release."}, -100, 100, 1.0f, "%+d"},
            temperature))
        pendingTemperature_ = temperature;
    if (pendingTemperature_ && !ImGui::IsItemActive())
    {
        settings.whiteBalance.temperature = float(*pendingTemperature_) / 100.0f;
        pendingTemperature_.reset();
    }

    ImGui::SeparatorText("Lighting");
    float sunKlux = settings.sunIntensity / 1000.0f;
    if (drawNumber({{"Sun", "Sun intensity. Only the strongest directional light is used."},
                    0.0f,
                    std::max(150.0f, renderer_.sceneDefaults().sunIntensity / 1000.0f),
                    0.5f,
                    "%.1f klx"},
                   sunKlux))
        settings.sunIntensity = sunKlux * 1000.0f;
    float environmentKlux = settings.environmentIntensity / 1000.0f;
    if (drawNumber({{"Environment", "Diffuse and specular IBL in kilolux."},
                    0.0f,
                    100.0f,
                    0.25f,
                    "%.2f klx"},
                   environmentKlux))
        settings.environmentIntensity = environmentKlux * 1000.0f;
    drawNumber({{"IBL Rotation", "Rotate the environment and Sun around the Y axis."},
                -360.0f,
                360.0f,
                0.5f,
                "%.1f deg"},
               settings.environmentRotationDegrees);
    drawPropertyCheckbox({"Shadows", "Cast shadows from scene lights."}, settings.shadows);
    if (settings.shadows)
    {
        ImGui::Indent();
        drawNumber({{"Cascades", "Number of directional shadow maps."},
                    1,
                    SceneRenderSettings::maxShadowCascades,
                    0.1f,
                    "%d"},
                   settings.shadowCascades);
        drawNumber({{"Max Distance", "Directional shadow range. 0 for Auto."},
                    0.0f,
                    std::numeric_limits<float>::max(),
                    0.1f,
                    "%.2f",
                    "Auto"},
                   settings.shadowDistance);
        ImGui::Unindent();
    }

    ImGui::SeparatorText("Effects");
    auto& samples = renderer_.settings.msaaSamples;
    const auto sampleLabel = [](uint32_t count)
    {
        return count == 4 ? "4x" : count == 2 ? "2x" : "Off";
    };
    ImGui::BeginDisabled(!renderer_.supportsMsaa(2) && !renderer_.supportsMsaa(4));
    if (beginPropertyCombo({"MSAA", "Smooth geometry edges with multiple samples per pixel."},
                           "##MSAA", sampleLabel(samples)))
    {
        for (uint32_t count : {1u, 2u, 4u})
        {
            if (!renderer_.supportsMsaa(count))
                continue;
            if (ImGui::Selectable(sampleLabel(count), count == samples))
                samples = count;
            if (count == samples)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    drawPropertyCheckbox({"SSAO", "Reduce indirect light near contacts and corners."},
                         settings.ssao);
    drawPropertyCheckbox({"SSR", "Reflect visible objects on smooth surfaces."}, settings.ssr);
    drawPropertyCheckbox({"Bloom", "Glow around bright pixels."}, settings.bloom);

    ImGui::Separator();
    const bool gpuDriven = renderer_.supportsGpuDriven();
    ImGui::BeginDisabled(!gpuDriven);
    drawPropertyCheckbox({"GPU Driven", gpuDriven ? "Cull and batch rigid meshes on the GPU."
                                                  : "Indirect drawing unavailable on this GPU."},
                         renderer_.settings.gpuDriven);
    ImGui::EndDisabled();
    if (drawPropertyButton({"Reset Defaults##Rendering", "Restore scene rendering defaults."}))
    {
        settings = renderer_.sceneDefaults();
        if (showEditorCamera)
        {
            const auto previous = camera;
            camera.verticalFovDegrees = CameraSettings{}.verticalFovDegrees;
            camera.exposure = {};
            if (previous != camera)
                editing_.markModified();
        }
    }
    editing_.markModified(before != settings);
}
