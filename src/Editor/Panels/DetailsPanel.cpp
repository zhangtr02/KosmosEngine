#include "Editor/Editor.h"

#include "PropertyWidgets.h"
#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <limits>

using namespace PropertyWidgets;

namespace
{
bool drawCameraSettings(CameraSettings& settings, bool showPlanes)
{
    const auto before = settings;
    auto& exposure = settings.exposure;
    drawNumber({{"FOV", "Vertical field of view."}, 10.0f, 120.0f, 0.5f, "%.1f deg"},
               settings.verticalFovDegrees);
    if (showPlanes)
    {
        drawNumber({{"Near", "Near clipping distance."}, 0.00001f, 10000.0f, 0.001f, "%.5f"},
                   settings.nearPlane);
        drawNumber({{"Far", "Far clipping distance. 0 fits the scene."},
                    0.0f,
                    1000000.0f,
                    0.1f,
                    "%.3f",
                    "Auto"},
                   settings.farPlane);
        if (settings.farPlane > 0 && settings.farPlane <= settings.nearPlane)
            settings.farPlane =
                before.farPlane > settings.farPlane ? 0.0f : settings.nearPlane + 0.01f;
    }
    drawPropertyCheckbox({"Auto Exposure", "Adapt to the scene's brightness."}, exposure.automatic);
    if (exposure.automatic)
    {
        drawNumber({{"Compensation", "Adjust metered exposure. +1 EV doubles brightness."},
                    -16.0f,
                    3.0f,
                    0.1f,
                    "%+.1f EV"},
                   exposure.compensation);
    }
    else
    {
        drawNumber(
            {{"Aperture", "Lower f-numbers let in more light."}, 1.0f, 32.0f, 0.1f, "f/%.1f"},
            exposure.aperture);
        int shutter = static_cast<int>(std::round(1.0f / exposure.shutterSeconds));
        if (drawNumber({{"Shutter Speed", "Enter 125 for 1/125 second."}, 1, 1000, 1.0f, "1/%d s"},
                       shutter))
            exposure.shutterSeconds = 1.0f / float(shutter);
        drawNumber(
            {{"ISO", "Higher sensitivity increases exposure."}, 25.0f, 6400.0f, 5.0f, "%.0f"},
            exposure.iso);
    }

    return before != settings;
}

bool drawCameraController(Scene& scene, Entity camera)
{
    auto* controller = scene.tryGet<CameraControllerComponent>(camera);
    bool enabled = controller != nullptr;
    drawPropertyCheckbox(
        {"Free Flight", "Control this camera in Play Mode when it is the main camera."}, enabled);
    if (!enabled)
    {
        if (!controller)
            return false;
        scene.remove<CameraControllerComponent>(camera);
        return true;
    }
    const bool added = !controller;
    if (added)
        controller = &scene.add<CameraControllerComponent>(camera);
    bool changed = added;
    changed |= drawNumber({{"Speed", "Scene units per second."}, 0.001f, 10000.0f, 0.05f, "%.3f"},
                          controller->moveSpeed);
    changed |= drawNumber(
        {{"Sensitivity", "Look rotation in degrees per mouse unit."}, 0.001f, 5.0f, 0.001f, "%.3f"},
        controller->lookSensitivity);
    changed |= drawNumber(
        {{"Boost", "Speed multiplier while holding Shift."}, 1.0f, 100.0f, 0.1f, "%.1fx"},
        controller->boostMultiplier);
    return changed;
}

bool drawLightProperties(LightComponent& light, bool& editingAngle)
{
    const auto before = light;
    const bool spot = light.type == LightComponent::Type::Spot;
    ImGui::SeparatorText(spot ? "Spot Light" : "Point Light");
    constexpr Property color{"Color", "Linear RGB light color."};
    drawPropertyLabel(color, ImGui::GetFontSize() * 8.0f);
    ImGui::ColorEdit3("##LightColor", &light.color.x, ImGuiColorEditFlags_Float);
    drawPropertyTooltip(color);
    constexpr float maximum = std::numeric_limits<float>::max();
    drawNumber({{"Intensity", "Light intensity in candela."},
                0.0f,
                maximum,
                std::max(1.0f, light.intensity * 0.01f),
                "%.1f cd"},
               light.intensity);
    drawNumber({{"Range", "Maximum distance. Zero is unlimited."},
                0.0f,
                maximum,
                0.01f,
                "%.2f",
                "Unlimited"},
               light.range);
    if (spot)
    {
        drawNumber({{"Inner Angle", "Full intensity inside this half angle."},
                    0.0f,
                    light.outerAngle,
                    0.25f,
                    "%.1f deg"},
                   light.innerAngle);
        editingAngle = ImGui::IsItemActive();
        drawNumber(
            {{"Outer Angle", "Cone half angle around local -Z."}, 0.1f, 90.0f, 0.25f, "%.1f deg"},
            light.outerAngle);
        editingAngle |= ImGui::IsItemActive();
        light.innerAngle = std::min(light.innerAngle, light.outerAngle);
    }
    drawPropertyCheckbox({"Shadows", "Only the first enabled local light gets a shadow map."},
                         light.castsShadows);
    return light != before;
}
} // namespace

void Editor::drawInspector(bool& editingLightAngle)
{
    if (!ImGui::BeginTabBar("Inspector", ImGuiTabBarFlags_FittingPolicyScroll))
        return;
    // A new selection reveals its properties. Keep the two scroll positions separate.
    const bool changed = selected_ != inspected_;
    const auto flags =
        changed && selected_ ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
    if (ImGui::BeginTabItem("Details", nullptr, flags))
    {
        if (ImGui::BeginChild("Properties"))
        {
            if (changed)
                ImGui::SetScrollY(0);
            drawDetailsPanel(editingLightAngle);
            inspected_ = selected_;
        }
        ImGui::EndChild();
        ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Rendering"))
    {
        if (ImGui::BeginChild("RenderingSettings"))
            drawRenderingSettings();
        ImGui::EndChild();
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
    if (!selected_)
        inspected_ = {};
}

void Editor::drawDetailsPanel(bool& editingLightAngle)
{
    if (selected_)
    {
        const auto entity = selected_;
        auto* model = scene_.tryGet<ModelComponent>(entity);
        ImGui::TextWrapped("%s", scene_.entities().name(entity).c_str());
        ImGui::SeparatorText("Transform");
        auto local = scene_.transforms().local(entity);
        const float radius = model ? model->asset().bounds.radius() : 1.0f;
        const float moveStep = std::clamp(radius * 0.03f, 0.0001f, 0.2f);
        drawNumber({{"Position", "Local XYZ in scene units."},
                    0.0f,
                    0.0f,
                    moveStep,
                    "%.5g",
                    nullptr,
                    ImGuiSliderFlags_NoRoundToFormat},
                   local.position.x, 3);
        drawNumber({{"Rotation", "Local XYZ angles in degrees."}, 0.0f, 0.0f, 0.5f, "%.1f"},
                   local.rotation.x, 3);
        if (canScaleSelection())
            drawNumber(
                {{"Scale", "Size multiplier along local axes."}, 0.001f, 1000.0f, 0.01f, "%.3f"},
                local.scale.x, 3);
        if (scene_.transforms().setLocal(selected_, local))
            dirty_ = true;
        if (auto* camera = scene_.tryGet<CameraComponent>(entity))
        {
            ImGui::PushID(static_cast<int>(entity.id));
            ImGui::SeparatorText("Camera");
            bool main = scene_.mainCamera() == entity;
            drawPropertyCheckbox({"Main Camera", "Use this camera in Play Mode."}, main);
            if (main != (scene_.mainCamera() == entity))
            {
                scene_.setMainCamera(main ? entity : Entity{});
                dirty_ = true;
            }
            if (drawCameraSettings(camera->settings, true))
                dirty_ = true;
            if (!scene_.tryGet<CharacterControllerComponent>(scene_.transforms().parent(entity)) &&
                drawCameraController(scene_, entity))
                dirty_ = true;
            ImGui::PopID();
        }
        if (model)
            drawModelProperties(*model);
        if (auto* light = scene_.tryGet<LightComponent>(entity);
            light && drawLightProperties(*light, editingLightAngle))
            dirty_ = true;
        drawPhysicsProperties();
    }
    else
    {
        ImGui::TextDisabled("No selection");
    }
}

void Editor::drawModelProperties(ModelComponent& model)
{
    const auto oldVariant = model.materialVariant;
    const auto& variants = model.asset().scene->materialVariants;
    if (!variants.empty())
    {
        const auto variant = model.materialVariant;
        const char* name = variant < variants.size() ? variants[variant].c_str() : "Default";
        if (beginPropertyCombo({"Material Variant", "Material sets from the model."},
                               "##MaterialVariant", name))
        {
            if (ImGui::Selectable("Default", variant == defaultMaterialVariant))
                model.materialVariant = defaultMaterialVariant;
            for (uint32_t i = 0; i < variants.size(); ++i)
            {
                ImGui::PushID(i);
                if (ImGui::Selectable(variants[i].c_str(), variant == i))
                    model.materialVariant = i;
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
    }
    if (oldVariant != model.materialVariant)
        dirty_ = true;
    if (auto* animator = model.animator())
        drawAnimationControls(*animator);
}

void Editor::drawAnimationControls(Animator& animator)
{
    const auto& clips = animator.clips();
    ImGui::SeparatorText("Animation");
    if (beginPropertyCombo({"Clip", "Select a clip and play it from the start."}, "##AnimationClip",
                           clips[animator.clipIndex()].name.c_str()))
    {
        for (size_t i = 0; i < clips.size(); ++i)
        {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(clips[i].name.c_str(), animator.clipIndex() == i))
            {
                animator.play(i);
                dirty_ = true;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }

    if (drawPropertyButton(animator.isPlaying() ? Property{"Pause", "Hold the current pose."}
                                                : Property{"Play", "Loop the clip."}))
    {
        animator.setPlaying(!animator.isPlaying());
        dirty_ = true;
    }
    ImGui::SameLine();
    if (drawPropertyButton({"Reset", "Stop and restore the rest pose."}))
    {
        animator.reset();
        dirty_ = true;
    }
    const auto duration = clips[animator.clipIndex()].duration;
    float time = animator.time();
    if (duration > 0.0f &&
        drawNumber(
            {{"Time", "Scrubbing pauses playback."}, 0.0f, duration, duration / 200.0f, "%.2f s"},
            time))
    {
        animator.seek(time);
        dirty_ = true;
    }
}

void Editor::drawRenderingSettings()
{
    auto& settings = scene_.rendering;
    const auto before = settings;
    const bool showEditorCamera = !previewCamera_;
    if (showEditorCamera)
    {
        ImGui::SeparatorText("Editor Camera");
        if (drawCameraSettings(camera_.settings, false))
            dirty_ = true;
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
            const auto previous = camera_.settings;
            camera_.settings.verticalFovDegrees = CameraSettings{}.verticalFovDegrees;
            camera_.settings.exposure = {};
            if (previous != camera_.settings)
                dirty_ = true;
        }
    }
    if (before != settings)
        dirty_ = true;
}
