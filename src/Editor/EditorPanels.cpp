#include "Editor.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <imgui.h>
#include <limits>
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
bool drawLight(LightComponent& light, bool& editingAngle)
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
        drawNumber({{"Inner angle", "Full intensity inside this half angle."},
                    0.0f,
                    light.outerAngle,
                    0.25f,
                    "%.1f deg"},
                   light.innerAngle);
        editingAngle = ImGui::IsItemActive();
        drawNumber(
            {{"Outer angle", "Cone half angle around local -Z."}, 0.1f, 90.0f, 0.25f, "%.1f deg"},
            light.outerAngle);
        editingAngle |= ImGui::IsItemActive();
        light.innerAngle = std::min(light.innerAngle, light.outerAngle);
    }
    drawPropertyCheckbox({"Shadows", "Only the first enabled local light gets a shadow map."},
                         light.castsShadows);
    return light != before;
}
} // namespace

void Editor::drawScene(float aspect)
{
    bool create = false;
    if (ImGui::BeginMenuBar())
    {
        ImGui::TextUnformatted("Scene");
        const float size = ImGui::GetFrameHeight();
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() - size - ImGui::GetStyle().FramePadding.x);
        ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(0, 0, 0, 0));
        create = ImGui::Button("+", {size, size});
        ImGui::PopStyleColor();
        ImGui::SetItemTooltip("Create");
        ImGui::EndMenuBar();
    }

    Entity objectToDelete;
    constexpr const char* payloadType = "SceneEntity";
    Entity droppedChild, dropParent;
    const auto dropOn = [&](Entity parent)
    {
        if (!ImGui::BeginDragDropTarget())
            return;
        const auto* payload = ImGui::GetDragDropPayload();
        if (payload->IsDataType(payloadType))
        {
            const auto child = *static_cast<const Entity*>(payload->Data);
            if (openingScene_.empty() && scene_.canParent(child, parent) &&
                scene_.get(child).parent() != parent && ImGui::AcceptDragDropPayload(payloadType))
            {
                droppedChild = child;
                dropParent = parent;
            }
        }
        ImGui::EndDragDropTarget();
    };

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
        if (!object.children().empty())
        {
            ImGui::Indent();
            for (const auto child : object.children())
                self(self, child);
            ImGui::Unindent();
        }
    };
    for (const auto root : scene_.roots())
        drawRow(drawRow, root);
    // Keep a root drop target below the last row even when the list scrolls.
    auto space = ImGui::GetContentRegionAvail();
    space.x = std::max(space.x, 1.0f);
    space.y = std::max(space.y, ImGui::GetFrameHeight());
    if (scene_.objects().empty())
        ImGui::GetWindowDrawList()->AddText(ImGui::GetCursorScreenPos(),
                                            ImGui::GetColorU32(ImGuiCol_TextDisabled),
                                            "No scene objects");
    if (ImGui::InvisibleButton("##SceneRoot", space))
        selected_ = {};
    if (create)
        ImGui::OpenPopup("CreateObject");
    if (ImGui::BeginPopupContextItem("CreateObject"))
    {
        if (ImGui::MenuItem("Empty"))
            addObject("Empty");
        if (ImGui::MenuItem("Point Light"))
            addObject("Point Light", {}, LightComponent{});
        if (ImGui::MenuItem("Spot Light"))
            addObject("Spot Light", {}, LightComponent{LightComponent::Type::Spot});
        ImGui::EndPopup();
    }
    dropOn({});
    // Mutate the hierarchy only after the row traversal has released its iterators.
    if (droppedChild && scene_.setParent(droppedChild, dropParent, true))
    {
        selected_ = droppedChild;
        dirty_ = true;
    }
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
    const auto* selected = assets_.find(selectedAsset_);
    ImGui::BeginDisabled(!selected);
    if (ImGui::Button("Add to Scene"))
    {
        const bool firstModel = !scene_.hasModels();
        if (addObject(selected->name, selected->model) && firstModel)
            frameObject(selected_, aspect);
    }
    ImGui::EndDisabled();
    constexpr Property unloadUnused{"Unload Unused", "Unload assets unused by the current scene."};
    const float unloadWidth = ImGui::CalcTextSize(unloadUnused.label).x + style.FramePadding.x * 2.0f;
    if (rightEdge - ImGui::GetItemRectMax().x > style.ItemSpacing.x + unloadWidth)
        ImGui::SameLine();
    ImGui::BeginDisabled(importJob_.valid() || assets_.models().empty());
    if (drawPropertyButton(unloadUnused))
    {
        assets_.unloadUnused(scene_);
        if (!assets_.find(selectedAsset_))
            selectedAsset_ = {};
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
    std::optional<ModelId> metadataToShow;
    std::optional<ModelId> unload;
    for (const auto& asset : assets_.models())
    {
        if (asset.name.find(filter_) == std::string::npos)
            continue;
        any = true;
        const auto id = asset.id();
        ImGui::PushID(static_cast<int>(id.index));
        if (ImGui::Selectable(asset.name.c_str(), selectedAsset_ == id))
            selectedAsset_ = id;
        if (ImGui::BeginPopupContextItem())
        {
            if (asset.xmp && ImGui::MenuItem("Show Metadata"))
                metadataToShow = id;
            const bool inUse = scene_.uses(id);
            if (ImGui::MenuItem("Unload", nullptr, false, !inUse && !importJob_.valid()))
                unload = id;
            if (inUse && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Used by the scene.");
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    if (!any && !assets_.models().empty())
        ImGui::TextDisabled("No matching assets");
    ImGui::EndChild();

    if (unload && assets_.unload(*unload, scene_) && selectedAsset_ == *unload)
        selectedAsset_ = {};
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
        const auto* asset = assets_.find(metadataAsset_);
        if (!asset || !asset->xmp)
        {
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }
        const auto& metadata = *asset->xmp;
        ImGui::TextUnformatted(asset->name.c_str());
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

void Editor::drawDetails(bool& editingLightAngle)
{
    if (selected_)
    {
        auto& object = scene_.get(selected_);
        ImGui::TextWrapped("%s", object.name.c_str());
        ImGui::SeparatorText("Transform");
        auto local = object.local();
        const float radius = object.model ? object.model->asset().bounds.radius() : 1.0f;
        const float moveStep = std::clamp(radius * 0.03f, 0.0001f, 0.2f);
        drawNumber({{"Position", "Local XYZ in scene units."}, 0.0f, 0.0f, moveStep, "%.4f"},
                   local.position.x, 3);
        drawNumber({{"Rotation", "Local XYZ angles in degrees."}, 0.0f, 0.0f, 0.5f, "%.1f"},
                   local.rotation.x, 3);
        drawNumber({{"Scale", "Size multiplier along local axes."}, 0.001f, 1000.0f, 0.01f, "%.3f"},
                   local.scale.x, 3);
        if (scene_.setLocalTransform(selected_, local))
            dirty_ = true;
        if (object.model)
            drawModel(*object.model);
        if (object.light && drawLight(*object.light, editingLightAngle))
            dirty_ = true;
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

void Editor::drawModel(ModelComponent& model)
{
    const auto oldVariant = model.materialVariant;
    const auto& variants = model.asset().scene->materialVariants;
    if (!variants.empty())
    {
        const auto variant = model.materialVariant;
        const char* name = variant < variants.size() ? variants[variant].c_str() : "Default";
        if (beginPropertyCombo({"Material variant", "Material sets from the model."},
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
    if (!model.asset().scene->clips.empty())
        drawAnimation(model);
}

void Editor::drawAnimation(ModelComponent& model)
{
    const auto& clips = model.asset().scene->clips;
    ImGui::SeparatorText("Animation");
    if (beginPropertyCombo({"Clip", "Play from the start."}, "##AnimationClip",
                           clips[model.clip()].name.c_str()))
    {
        for (size_t i = 0; i < clips.size(); ++i)
        {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(clips[i].name.c_str(), model.clip() == i))
            {
                model.playClip(i);
                dirty_ = true;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }

    if (drawPropertyButton(model.playing() ? Property{"Pause", "Hold the current pose."}
                                           : Property{"Play", "Loop the clip."}))
    {
        model.setPlaying(!model.playing());
        dirty_ = true;
    }
    ImGui::SameLine();
    if (drawPropertyButton({"Reset", "Stop and restore the rest pose."}))
    {
        model.resetAnimation();
        dirty_ = true;
    }
    const auto duration = clips[model.clip()].duration;
    float time = model.time();
    if (duration > 0.0f &&
        drawNumber(
            {{"Time", "Scrubbing pauses playback."}, 0.0f, duration, duration / 200.0f, "%.2f s"},
            time))
    {
        model.seek(time);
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
    const auto memory = [](VkDeviceSize bytes)
    {
        if (bytes && bytes < 1024 * 1024)
            return std::format("{:.1f} KiB", bytes / 1024.0);
        return std::format("{:.1f} MiB", bytes / 1048576.0);
    };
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
    }
    const bool textures = ImGui::TreeNodeEx("Render Targets", flags);
    drawPropertyTooltip({"Render Targets", "Frame graph targets only. Pool size includes idle images."});
    value(memory(profile_.textures.bytes));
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
    auto& settings = scene_.rendering;
    const auto before = settings;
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
    if (drawNumber({{"Sun", "Editor sun in kilolux. The strongest directional light wins."},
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
    drawNumber({{"IBL rotation", "Rotate the environment and Sun around the Y axis."},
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
        drawNumber({{"Max distance", "Directional shadow range. 0 for Auto."},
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
    if (drawPropertyButton({"Reset##Rendering", "Restore scene rendering defaults."}))
        settings = renderer_.sceneDefaults();
    if (before != settings)
        dirty_ = true;
}
