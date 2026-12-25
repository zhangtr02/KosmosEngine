#include "Inspector.h"

#include "Editor/UI/PropertyWidgets.h"
#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <limits>

using namespace PropertyWidgets;

bool Inspector::drawCameraSettings(CameraSettings& settings, bool showPlanes)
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

namespace
{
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

void Inspector::draw(CameraSettings& camera, bool preview, bool& editingLightAngle)
{
    if (!ImGui::BeginTabBar("Inspector", ImGuiTabBarFlags_FittingPolicyScroll))
        return;
    // A new selection reveals its properties. Keep the two scroll positions separate.
    const auto selected = editing_.selected();
    const bool changed = selected != inspected_;
    const auto flags = changed && selected ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
    if (ImGui::BeginTabItem("Details", nullptr, flags))
    {
        if (ImGui::BeginChild("Properties"))
        {
            if (changed)
                ImGui::SetScrollY(0);
            drawDetails(editingLightAngle);
            inspected_ = selected;
        }
        ImGui::EndChild();
        ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Rendering"))
    {
        if (ImGui::BeginChild("RenderingSettings"))
            drawRenderingSettings(camera, preview);
        ImGui::EndChild();
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
    if (!selected)
        inspected_ = {};
}

void Inspector::drawDetails(bool& editingLightAngle)
{
    const auto entity = editing_.selected();
    if (!entity)
    {
        ImGui::TextDisabled("No selection");
        return;
    }
    auto& scene = editing_.scene();
    auto* model = scene.tryGet<ModelComponent>(entity);
    ImGui::TextWrapped("%s", scene.entities().name(entity).c_str());
    ImGui::SeparatorText("Transform");
    auto local = scene.transforms().local(entity);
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
    if (editing_.canScaleSelection())
        drawNumber({{"Scale", "Size multiplier along local axes."}, 0.001f, 1000.0f, 0.01f, "%.3f"},
                   local.scale.x, 3);
    editing_.setTransform(entity, local);
    if (auto* camera = scene.tryGet<CameraComponent>(entity))
    {
        ImGui::PushID(static_cast<int>(entity.id));
        ImGui::SeparatorText("Camera");
        bool main = scene.mainCamera() == entity;
        drawPropertyCheckbox({"Main Camera", "Use this camera in Play Mode."}, main);
        if (main != (scene.mainCamera() == entity))
        {
            scene.setMainCamera(main ? entity : Entity{});
            editing_.markModified();
        }
        if (drawCameraSettings(camera->settings, true))
            editing_.markModified();
        if (!scene.tryGet<CharacterControllerComponent>(scene.transforms().parent(entity)) &&
            drawCameraController(scene, entity))
            editing_.markModified();
        ImGui::PopID();
    }
    if (model)
        drawModelProperties(*model);
    if (auto* light = scene.tryGet<LightComponent>(entity);
        light && drawLightProperties(*light, editingLightAngle))
        editing_.markModified();
    drawPhysicsProperties(scene, entity);
}

void Inspector::drawModelProperties(ModelComponent& model)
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
        editing_.markModified();
    if (auto* animator = model.animator())
        drawAnimationControls(*animator);
}

void Inspector::drawAnimationControls(Animator& animator)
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
                editing_.markModified();
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }

    if (drawPropertyButton(animator.isPlaying() ? Property{"Pause", "Hold the current pose."}
                                                : Property{"Play", "Loop the clip."}))
    {
        animator.setPlaying(!animator.isPlaying());
        editing_.markModified();
    }
    ImGui::SameLine();
    if (drawPropertyButton({"Reset", "Stop and restore the rest pose."}))
    {
        animator.reset();
        editing_.markModified();
    }
    const auto duration = clips[animator.clipIndex()].duration;
    float time = animator.time();
    if (duration > 0.0f &&
        drawNumber(
            {{"Time", "Scrubbing pauses playback."}, 0.0f, duration, duration / 200.0f, "%.2f s"},
            time))
    {
        animator.seek(time);
        editing_.markModified();
    }
}
