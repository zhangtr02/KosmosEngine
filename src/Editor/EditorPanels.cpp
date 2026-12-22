#include "Editor.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <imgui.h>
#include <limits>
#include <map>
#include <type_traits>

namespace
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
};

void drawPropertyTooltip(const Property& property, bool numeric = false)
{
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled) &&
        ImGui::BeginTooltip())
    {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32.0f);
        ImGui::TextUnformatted(property.description);
        if (numeric)
            ImGui::TextDisabled("Drag or Ctrl-click to edit.");
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

void drawPropertyLabel(const Property& property, float fieldWidth, bool numeric = false)
{
    const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
    const bool fitsOnOneLine = ImGui::CalcTextSize(property.label).x + gap + fieldWidth <=
                               ImGui::GetContentRegionAvail().x;
    if (fitsOnOneLine)
        ImGui::AlignTextToFramePadding();
    ImGui::TextWrapped("%s", property.label);
    drawPropertyTooltip(property, numeric);
    if (fitsOnOneLine)
        ImGui::SameLine(0.0f, gap);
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
                                            ImGuiSliderFlags_ClampOnInput);
    drawPropertyTooltip(property.text, true);
    ImGui::PopID();
    return changed;
}

void drawPropertyCheckbox(const Property& property, bool& value)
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

bool beginPropertyCombo(const Property& property, const char* id, const char* preview)
{
    drawPropertyLabel(property, ImGui::GetFontSize() * 6.0f);
    const bool open = ImGui::BeginCombo(id, preview);
    if (!open)
        drawPropertyTooltip(property);
    return open;
}

bool drawPropertyButton(const Property& property)
{
    const bool clicked = ImGui::Button(property.label);
    drawPropertyTooltip(property);
    return clicked;
}
} // namespace

void Editor::drawScene(float aspect)
{
    Entity objectToDelete;
    if (scene_.objects().empty())
    {
        ImGui::TextDisabled("No scene objects");
        return;
    }

    constexpr const char* payloadType = "SceneEntity";
    const auto dropOn = [&](Entity parent)
    {
        if (!ImGui::BeginDragDropTarget())
            return;
        const auto* payload = ImGui::GetDragDropPayload();
        if (payload->IsDataType(payloadType))
        {
            const auto child = *static_cast<const Entity*>(payload->Data);
            if (openingScene_.empty() && scene_.canParent(child, parent) &&
                scene_.get(child).parent() != parent && ImGui::AcceptDragDropPayload(payloadType) &&
                scene_.setParent(child, parent, true))
            {
                selected_ = child;
                dirty_ = true;
            }
        }
        ImGui::EndDragDropTarget();
    };

    // Group only the editor rows. Reparenting must not reorder draws.
    std::multimap<Entity, Entity> children;
    for (const auto& [entity, object] : scene_.objects())
        children.emplace(object.parent(), entity);
    const auto drawRow = [&](auto& self, Entity entity) -> void
    {
        const auto& object = scene_.get(entity);
        ImGui::PushID(static_cast<int>(entity.id));
        if (ImGui::Selectable(object.name.c_str(), selected_ == entity,
                              ImGuiSelectableFlags_AllowDoubleClick))
        {
            selected_ = entity;
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                frameObject(entity, aspect);
        }
        if (ImGui::BeginDragDropSource())
        {
            ImGui::SetDragDropPayload(payloadType, &entity, sizeof(entity));
            ImGui::TextUnformatted(object.name.c_str());
            ImGui::EndDragDropSource();
        }
        dropOn(entity);
        if (ImGui::BeginPopupContextItem())
        {
            selected_ = entity;
            if (ImGui::MenuItem("Delete", "Del"))
                objectToDelete = entity;
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::PopID();
        const auto [first, last] = children.equal_range(entity);
        if (first != last)
        {
            ImGui::Indent();
            for (auto it = first; it != last; ++it)
                self(self, it->second);
            ImGui::Unindent();
        }
    };
    const auto [first, last] = children.equal_range(Entity{});
    for (auto it = first; it != last; ++it)
        drawRow(drawRow, it->second);
    // Keep a root drop target below the last row even when the list scrolls.
    auto space = ImGui::GetContentRegionAvail();
    space.x = std::max(space.x, 1.0f);
    space.y = std::max(space.y, ImGui::GetFrameHeight());
    if (ImGui::InvisibleButton("##SceneRoot", space))
        selected_ = {};
    dropOn({});
    if (openingScene_.empty() && selected_ && ImGui::IsWindowFocused() &&
        !ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Delete, false))
        objectToDelete = selected_;
    if (objectToDelete)
    {
        scene_.destroy(objectToDelete);
        selected_ = {};
        dirty_ = true;
    }
}

void Editor::drawAssets(float aspect)
{
    const auto& style = ImGui::GetStyle();
    const float rightEdge = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    ImGui::BeginDisabled(importJob_.valid());
    if (ImGui::Button("Import"))
        startImport(FileAction::Import);
    ImGui::EndDisabled();
    const float addWidth = ImGui::CalcTextSize("Add to Scene").x + style.FramePadding.x * 2.0f;
    if (rightEdge - ImGui::GetItemRectMax().x > style.ItemSpacing.x + addWidth)
        ImGui::SameLine();
    ImGui::BeginDisabled(!selectedAsset_);
    if (ImGui::Button("Add to Scene"))
    {
        const bool firstObject = scene_.objects().empty();
        if (addObject(*selectedAsset_) && firstObject)
            frameObject(selected_, aspect);
    }
    ImGui::EndDisabled();
    const float filterWidth = ImGui::CalcTextSize("Search assets").x + style.FramePadding.x * 4.0f;
    if (rightEdge - ImGui::GetItemRectMax().x > style.ItemSpacing.x + filterWidth)
        ImGui::SameLine();
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##filter", "Search assets", filter_, sizeof(filter_));
    if (!error_.empty())
        ImGui::TextWrapped("%s", error_.c_str());
    ImGui::Separator();

    ImGui::BeginChild("Asset list");
    bool any = false;
    std::optional<size_t> metadataToShow;
    for (size_t i = 0; i < assets_.size(); ++i)
    {
        const auto& asset = assets_[i];
        if (asset.name.find(filter_) == std::string::npos)
            continue;
        any = true;
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::Selectable(asset.name.c_str(), selectedAsset_ == i))
            selectedAsset_ = i;
        if (asset.xmp && ImGui::BeginPopupContextItem())
        {
            if (ImGui::MenuItem("Show Metadata"))
                metadataToShow = i;
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    if (!any && !assets_.empty())
        ImGui::TextDisabled("No matching assets");
    ImGui::EndChild();

    if (metadataToShow)
    {
        metadataAsset_ = *metadataToShow;
        ImGui::OpenPopup("Asset Metadata");
        const auto viewport = ImGui::GetMainViewport()->WorkSize;
        const float fontSize = ImGui::GetFontSize();
        ImGui::SetNextWindowSize(
            {std::min(32.0f * fontSize, viewport.x), std::min(20.0f * fontSize, viewport.y)},
            ImGuiCond_Appearing);
    }
    if (ImGui::BeginPopupModal("Asset Metadata", nullptr, ImGuiWindowFlags_NoSavedSettings))
    {
        const auto& asset = assets_[metadataAsset_];
        const auto& metadata = *asset.xmp;
        ImGui::TextUnformatted(asset.name.c_str());
        ImGui::Separator();
        ImGui::BeginChild("Metadata fields", {0.0f, -ImGui::GetFrameHeightWithSpacing()});
        const std::pair<const char*, const std::string&> fields[]{
            {"Title", metadata.title},
            {"Author", metadata.author},
            {"Description", metadata.description}};
        for (const auto& [label, value] : fields)
            if (!value.empty())
            {
                ImGui::TextDisabled("%s", label);
                ImGui::TextWrapped("%s", value.c_str());
            }
        ImGui::EndChild();
        if (ImGui::Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void Editor::drawDetails()
{
    if (selected_)
    {
        auto& object = scene_.get(selected_);
        ImGui::TextWrapped("%s", object.name.c_str());
        ImGui::SeparatorText("Transform");
        auto& local = object.local;
        const auto before = local;
        const auto oldVariant = object.materialVariant;
        const float moveStep = std::clamp(object.model().bounds.radius() * 0.03f, 0.0001f, 0.2f);
        drawNumber({{"Position", "Local XYZ in scene units."}, 0.0f, 0.0f, moveStep, "%.4f"},
                   local.position.x, 3);
        drawNumber({{"Rotation", "Local XYZ angles in degrees."}, 0.0f, 0.0f, 0.5f, "%.1f"},
                   local.rotation.x, 3);
        drawNumber({{"Scale", "Size multiplier along local axes."}, 0.001f, 1000.0f, 0.01f, "%.3f"},
                   local.scale.x, 3);
        const auto& variants = object.model().scene->materialVariants;
        if (!variants.empty())
        {
            const auto variant = object.materialVariant;
            const char* name = variant < variants.size() ? variants[variant].c_str() : "Default";
            if (beginPropertyCombo({"Material variant", "Material sets from the model."},
                                   "##MaterialVariant", name))
            {
                if (ImGui::Selectable("Default", variant == defaultMaterialVariant))
                    object.materialVariant = defaultMaterialVariant;
                for (uint32_t i = 0; i < variants.size(); ++i)
                {
                    ImGui::PushID(i);
                    if (ImGui::Selectable(variants[i].c_str(), variant == i))
                        object.materialVariant = i;
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
        }
        if (local != before || oldVariant != object.materialVariant)
            dirty_ = true;
        if (!object.model().scene->clips.empty())
            drawAnimation(object);
    }
    else
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("Select a scene object");
        ImGui::PopStyleColor();
    }
    constexpr Property rendering{"Rendering", "Lighting and post-processing."};
    const bool showRendering = ImGui::CollapsingHeader(rendering.label);
    drawPropertyTooltip(rendering);
    if (showRendering)
        drawRenderingSettings();
}

void Editor::drawAnimation(SceneObject& object)
{
    const auto& clips = object.model().scene->clips;
    ImGui::SeparatorText("Animation");
    if (beginPropertyCombo({"Clip", "Play from the start."}, "##AnimationClip",
                           clips[object.clip()].name.c_str()))
    {
        for (size_t i = 0; i < clips.size(); ++i)
        {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(clips[i].name.c_str(), object.clip() == i))
            {
                object.playClip(i);
                dirty_ = true;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }

    if (drawPropertyButton(object.playing() ? Property{"Pause", "Hold the current pose."}
                                            : Property{"Play", "Loop the clip."}))
    {
        object.setPlaying(!object.playing());
        dirty_ = true;
    }
    ImGui::SameLine();
    if (drawPropertyButton({"Reset", "Stop and restore the rest pose."}))
    {
        object.resetAnimation();
        dirty_ = true;
    }
    const auto duration = clips[object.clip()].duration;
    float time = object.time();
    if (duration > 0.0f &&
        drawNumber(
            {{"Time", "Scrubbing pauses playback."}, 0.0f, duration, duration / 200.0f, "%.2f s"},
            time))
    {
        object.seek(time);
        dirty_ = true;
    }
}

void Editor::drawPerformance()
{
    // Keep a single completed frame on screen long enough to read its breakdown.
    if (ImGui::GetTime() >= nextProfileUpdate_ || profile_.cpuMs() == 0.0)
    {
        profile_ = renderer_.lastFrame();
        nextProfileUpdate_ = ImGui::GetTime() + 0.25;
    }
    const float width = ImGui::GetWindowWidth() / appliedScale_;
    ImGui::PushFont(nullptr, std::clamp(width / 13.5f, 12.0f, 15.0f));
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
        row("Fence wait", profile_.fenceMs);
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
    const bool geometry = ImGui::TreeNodeEx("Geometry", flags);
    drawPropertyTooltip({"Geometry",
                         "Visibility counts camera draws. Mesh draws count submissions, "
                         "including one per indirect batch. Triangles include repeated passes."});
    if (geometry)
    {
        count("Visible", profile_.visible);
        count("Culled", profile_.culled);
        count("Mesh draws", profile_.meshDraws);
        count("Triangles", profile_.triangles);
    }
    const bool lights = ImGui::TreeNodeEx("Lights", flags);
    drawPropertyTooltip({"Lights", "Point and spot lights only."});
    value(std::to_string(profile_.localLights));
    if (lights)
    {
        count("Clusters", profile_.clusters);
        count("Peak lights", profile_.clusters ? profile_.maxLightsPerCluster : 0);
    }
    const bool textures = ImGui::TreeNodeEx("Textures", flags);
    drawPropertyTooltip({"Textures", "Frame graph targets only. Pool size includes idle images."});
    value(std::format("{:.1f} MiB", profile_.textures.bytes / 1048576.0));
    if (textures)
    {
        count("Logical", profile_.textures.logical);
        count("Physical", profile_.textures.physical);
    }
    ImGui::PopStyleVar();
    ImGui::PopFont();
}

void Editor::drawRenderingSettings()
{
    const auto before = renderer_.sceneSettings();
    auto& settings = renderer_.settings;
    auto& exposure = settings.exposure;
    ImGui::SeparatorText("Camera");
    drawNumber({{"FOV", "Vertical field of view."}, 10.0f, 120.0f, 0.5f, "%.1f deg"},
               settings.verticalFovDegrees);
    drawPropertyCheckbox({"Auto exposure", "Adapt to the scene's brightness."}, exposure.automatic);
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
        if (drawNumber({{"Shutter speed", "Enter 125 for 1/125 second."}, 1, 1000, 1.0f, "1/%d s"},
                       shutter))
            exposure.shutterSeconds = 1.0f / float(shutter);
        drawNumber(
            {{"ISO", "Higher sensitivity increases exposure."}, 25.0f, 6400.0f, 5.0f, "%.0f"},
            exposure.iso);
    }

    ImGui::Separator();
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

    ImGui::Separator();
    float sunKlux = settings.sunIntensity / 1000.0f;
    if (drawNumber({{"Sun", "Editor sun in kilolux. The strongest directional light wins."},
                    0.0f,
                    std::max(150.0f, renderer_.defaultSettings().sunIntensity / 1000.0f),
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
    drawNumber({{"IBL rotation", "Rotate the environment and Sun around the Y axis."},
                -360.0f,
                360.0f,
                0.5f,
                "%.1f deg"},
               settings.environmentRotationDegrees);
    const bool supported = renderer_.supportsGpuDriven();
    ImGui::BeginDisabled(!supported);
    drawPropertyCheckbox({"GPU Driven", supported ? "Cull and batch rigid meshes on the GPU."
                                                  : "Indirect drawing unavailable on this GPU."},
                         settings.gpuDriven);
    ImGui::EndDisabled();
    drawPropertyCheckbox({"SSAO", "Reduce indirect light near contacts and corners."},
                         settings.ssao);
    drawPropertyCheckbox({"SSR", "Reflect visible objects on smooth surfaces."}, settings.ssr);
    drawPropertyCheckbox({"Shadows", "Cast shadows from scene lights."}, settings.shadows);
    if (settings.shadows)
    {
        ImGui::Indent();
        drawNumber({{"Cascades", "Number of directional shadow maps."},
                    1,
                    RenderSettings::maxShadowCascades,
                    0.1f,
                    "%d"},
                   settings.shadowCascades);
        drawNumber({{"Max distance", "Directional shadow range. 0 for Auto."},
                    0.0f,
                    std::numeric_limits<float>::max(),
                    0.1f,
                    "%.2f",
                    "Auto"},
                   settings.shadowDistance);
        ImGui::Unindent();
    }

    ImGui::Separator();
    drawPropertyCheckbox({"Bloom", "Glow around bright pixels."}, settings.bloom);
    if (drawPropertyButton({"Reset##Rendering", "Restore rendering defaults."}))
        renderer_.resetSettings();
    if (before != renderer_.sceneSettings())
        dirty_ = true;
}
