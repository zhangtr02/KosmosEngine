#include "Editor.h"

#include <GLFW/glfw3.h>
#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <utility>

namespace fs = std::filesystem;

namespace
{
std::optional<float> hitBounds(const ViewportRay& ray, const ModelBounds& bounds,
                               const glm::mat4& transform)
{
    const auto inverse = glm::inverse(transform);
    const glm::vec3 origin(inverse * glm::vec4(ray.origin, 1.0f));
    // Keep the world-space ray parameter when comparing differently scaled objects.
    const glm::vec3 direction(inverse * glm::vec4(ray.direction, 0.0f));
    float entry = -std::numeric_limits<float>::infinity();
    float exit = std::numeric_limits<float>::infinity();
    for (int axis = 0; axis < 3; ++axis)
    {
        if (direction[axis] == 0.0f)
        {
            if (origin[axis] < bounds.minimum[axis] || origin[axis] > bounds.maximum[axis])
                return {};
            continue;
        }
        const float a = (bounds.minimum[axis] - origin[axis]) / direction[axis];
        const float b = (bounds.maximum[axis] - origin[axis]) / direction[axis];
        entry = std::max(entry, std::min(a, b));
        exit = std::min(exit, std::max(a, b));
        if (entry > exit || exit < ray.nearDistance)
            return {};
    }
    return entry >= ray.nearDistance ? entry : exit;
}

bool beginPanel(const char* title, ImVec2 position, ImVec2 size)
{
    ImGui::SetNextWindowPos(position);
    ImGui::SetNextWindowSize(size);
    return ImGui::Begin(title, nullptr,
                        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                            ImGuiWindowFlags_NoBringToFrontOnFocus);
}
void drawPropertyLabel(const char* label, float fieldWidth)
{
    const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
    const bool fitsOnOneLine =
        ImGui::CalcTextSize(label).x + gap + fieldWidth <= ImGui::GetContentRegionAvail().x;
    if (fitsOnOneLine)
        ImGui::AlignTextToFramePadding();
    ImGui::TextWrapped("%s", label);
    if (fitsOnOneLine)
        ImGui::SameLine(0.0f, gap);
    ImGui::SetNextItemWidth(-1.0f);
}

bool drawPropertySlider(const char* label, float& value, float minimum, float maximum,
                        const char* format)
{
    drawPropertyLabel(label, ImGui::GetFontSize() * 5.5f);
    ImGui::PushID(label);
    const bool changed = ImGui::SliderFloat("##Value", &value, minimum, maximum, format,
                                            ImGuiSliderFlags_AlwaysClamp);
    ImGui::PopID();
    return changed;
}

void drawPropertyCheckbox(const char* label, bool& value)
{
    const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
    if (ImGui::GetFrameHeight() + gap + ImGui::CalcTextSize(label).x <=
        ImGui::GetContentRegionAvail().x)
    {
        ImGui::Checkbox(label, &value);
        return;
    }

    ImGui::PushID(label);
    ImGui::Checkbox("##Enabled", &value);
    ImGui::SameLine(0.0f, gap);
    ImGui::AlignTextToFramePadding();
    ImGui::TextWrapped("%s", label);
    if (ImGui::IsItemClicked())
        value = !value;
    ImGui::PopID();
}
} // namespace

Editor::Editor(GLFWwindow* window, VulkanRenderer& renderer) : window_(window), renderer_(renderer)
{
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    try
    {
        ImGui::GetIO().IniFilename = nullptr;
        ImGui::GetIO().Fonts->AddFontDefaultVector();
        if (!ImGui_ImplGlfw_InitForVulkan(window_, true))
            throw std::runtime_error("Initialize ImGui GLFW backend");
        syncOverlay();
    }
    catch (...)
    {
        destroyOverlay();
        throw;
    }
}

Editor::~Editor()
{
    stopImport_.store(true, std::memory_order_relaxed);
    if (importJob_.valid())
        importJob_.wait();
    if (!importDirectory_.empty())
    {
        std::error_code error;
        fs::remove_all(importDirectory_, error);
        if (error)
            std::cerr << "Could not clean temporary imports: " << error.message() << '\n';
    }
    destroyOverlay();
}

void Editor::destroyOverlay()
{
    vkDeviceWaitIdle(renderer_.overlayTarget().device);
    const auto& io = ImGui::GetIO();
    if (io.BackendRendererUserData)
        ImGui_ImplVulkan_Shutdown();
    if (io.BackendPlatformUserData)
        ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
}

void Editor::syncOverlay()
{
    const auto target = renderer_.overlayTarget();
    if (overlay_.format == target.format && overlay_.imageCount == target.imageCount)
        return;
    auto queueLock = renderer_.lockQueues();
    if (ImGui::GetIO().BackendRendererUserData)
    {
        if (vkDeviceWaitIdle(target.device) != VK_SUCCESS)
            throw std::runtime_error("Wait for editor overlay");
        ImGui_ImplVulkan_Shutdown();
    }
    overlay_ = target;
    ImGui_ImplVulkan_InitInfo info{};
    info.ApiVersion = VK_API_VERSION_1_3;
    info.Instance = target.instance;
    info.PhysicalDevice = target.physicalDevice;
    info.Device = target.device;
    info.QueueFamily = target.queueFamily;
    info.Queue = target.queue;
    info.DescriptorPoolSize = IMGUI_IMPL_VULKAN_MINIMUM_SAMPLED_IMAGE_POOL_SIZE;
    info.MinImageCount = 2;
    info.ImageCount = target.imageCount;
    info.UseDynamicRendering = true;
    auto& dynamic = info.PipelineInfoMain.PipelineRenderingCreateInfo;
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    dynamic.colorAttachmentCount = 1;
    dynamic.pColorAttachmentFormats = &overlay_.format;
    if (!ImGui_ImplVulkan_Init(&info))
        throw std::runtime_error("Initialize ImGui Vulkan backend");
}

float Editor::updateStyle()
{
    float scale = 1.0f;
    glfwGetWindowContentScale(window_, &scale, nullptr);
    scale = std::max(scale, 1.0f);
    if (scale == appliedScale_)
        return scale;

    ImGuiStyle style;
    ImGui::StyleColorsDark(&style);
    style.FontSizeBase = 16.0f;
    style.FontScaleDpi = scale;
    style.WindowPadding = {12.0f, 10.0f};
    style.FramePadding = {8.0f, 5.0f};
    style.ItemSpacing = {8.0f, 7.0f};
    style.WindowRounding = 5.0f;
    style.FrameRounding = 4.0f;
    style.Colors[ImGuiCol_WindowBg] = {0.019f, 0.022f, 0.029f, 1.0f};
    style.Colors[ImGuiCol_TitleBg] = {0.030f, 0.036f, 0.048f, 1.0f};
    style.Colors[ImGuiCol_TitleBgActive] = style.Colors[ImGuiCol_TitleBg];
    style.Colors[ImGuiCol_Border] = {0.055f, 0.065f, 0.085f, 1.0f};
    style.Colors[ImGuiCol_FrameBg] = {0.034f, 0.044f, 0.060f, 1.0f};
    style.Colors[ImGuiCol_Button] = {0.052f, 0.073f, 0.105f, 1.0f};
    style.Colors[ImGuiCol_Header] = style.Colors[ImGuiCol_Button];
    style.ScaleAllSizes(scale);
    ImGui::GetStyle() = style;
    appliedScale_ = scale;
    return scale;
}

glm::mat4 Editor::Object::transform() const
{
    const auto translation = glm::translate(glm::mat4(1.0f), position);
    return glm::scale(translation * glm::mat4_cast(glm::quat(glm::radians(rotation))), scale);
}

bool Editor::addObject(size_t asset)
{
    try
    {
        objects_.push_back({asset});
        selectedObject_ = objects_.size() - 1;
        error_.clear();
        return true;
    }
    catch (const std::exception& error)
    {
        error_ = error.what();
        return false;
    }
}

void Editor::frameObject(size_t index, float aspect)
{
    const auto& object = objects_[index];
    const auto& bounds =
        object.pose.world.empty() ? assets_[object.asset].model.bounds : object.pose.bounds;
    const auto center = (bounds.minimum + bounds.maximum) * 0.5f;
    const auto halfSize = (bounds.maximum - bounds.minimum) * 0.5f;
    const float radius = std::max(glm::length(halfSize * object.scale), 0.00001f);
    camera_.frameModel(glm::vec3(object.transform() * glm::vec4(center, 1.0f)), radius, aspect);
    selectedObject_ = index;
}

void Editor::frameAsset(size_t asset, float aspect)
{
    if (selectedObject_ && objects_[*selectedObject_].asset == asset)
    {
        frameObject(*selectedObject_, aspect);
        return;
    }
    if (const auto object = std::ranges::find(objects_, asset, &Object::asset); object != objects_.end())
        frameObject(static_cast<size_t>(object - objects_.begin()), aspect);
    else if (addObject(asset))
        frameObject(objects_.size() - 1, aspect);
}

void Editor::drawScene(float aspect)
{
    std::optional<size_t> objectToDelete;
    if (objects_.empty())
        ImGui::TextDisabled("No scene objects");
    for (size_t i = 0; i < objects_.size(); ++i)
    {
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::Selectable(assets_[objects_[i].asset].name.c_str(), selectedObject_ == i,
                              ImGuiSelectableFlags_AllowDoubleClick))
        {
            selectedObject_ = i;
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                frameObject(i, aspect);
        }
        if (ImGui::BeginPopupContextItem())
        {
            selectedObject_ = i;
            if (ImGui::MenuItem("Frame"))
                frameObject(i, aspect);
            if (ImGui::MenuItem("Delete", "Del"))
                objectToDelete = i;
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    if (selectedObject_ && ImGui::IsWindowFocused() && !ImGui::IsAnyItemActive() &&
        ImGui::IsKeyPressed(ImGuiKey_Delete, false))
        objectToDelete = selectedObject_;
    if (objectToDelete)
    {
        objects_.erase(objects_.begin() + *objectToDelete);
        selectedObject_.reset();
    }
}

void Editor::drawAssets(float aspect)
{
    const auto& style = ImGui::GetStyle();
    const float rightEdge = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    ImGui::BeginDisabled(importJob_.valid());
    if (ImGui::Button("Import"))
        importModel();
    ImGui::EndDisabled();
    const float addWidth = ImGui::CalcTextSize("Add to Scene").x + style.FramePadding.x * 2.0f;
    if (rightEdge - ImGui::GetItemRectMax().x > style.ItemSpacing.x + addWidth)
        ImGui::SameLine();
    ImGui::BeginDisabled(!selectedAsset_);
    if (ImGui::Button("Add to Scene"))
    {
        const bool firstObject = objects_.empty();
        if (addObject(*selectedAsset_) && firstObject)
            frameObject(objects_.size() - 1, aspect);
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
        if (ImGui::Selectable(asset.name.c_str(), selectedAsset_ == i,
                              ImGuiSelectableFlags_AllowDoubleClick))
        {
            selectedAsset_ = i;
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                frameAsset(i, aspect);
        }
        if (asset.xmp && ImGui::BeginPopupContextItem())
        {
            if (ImGui::MenuItem("Show Metadata"))
                metadataToShow = i;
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
        ImGui::SetNextWindowSize({std::min(32.0f * fontSize, viewport.x),
                                  std::min(20.0f * fontSize, viewport.y)},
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
            {"Title", metadata.title}, {"Author", metadata.author},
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
    if (selectedObject_)
    {
        auto& object = objects_[*selectedObject_];
        const auto& asset = assets_[object.asset];
        ImGui::TextWrapped("%s", asset.name.c_str());
        ImGui::SeparatorText("Transform");
        const float moveStep = std::clamp(asset.model.radius * 0.03f, 0.0001f, 0.2f);
        ImGui::PushItemWidth(-1.0f);
        ImGui::TextUnformatted("Position");
        ImGui::DragFloat3("##Position", &object.position.x, moveStep, 0.0f, 0.0f, "%.4f");
        ImGui::TextUnformatted("Rotation");
        ImGui::DragFloat3("##Rotation", &object.rotation.x, 0.5f, 0.0f, 0.0f, "%.1f");
        ImGui::TextUnformatted("Scale");
        ImGui::DragFloat3("##Scale", &object.scale.x, 0.01f, 0.001f, 1000.0f, "%.3f",
                          ImGuiSliderFlags_AlwaysClamp);
        ImGui::PopItemWidth();
        const auto& variants = asset.model.scene->materialVariants;
        if (!variants.empty())
        {
            const auto variant = object.materialVariant;
            const char* name = variant < variants.size() ? variants[variant].c_str() : "Default";
            drawPropertyLabel("Material variant", ImGui::GetFontSize() * 6.0f);
            if (ImGui::BeginCombo("##MaterialVariant", name))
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
        if (!asset.model.scene->clips.empty())
            drawAnimation(object, *asset.model.scene);
    }
    else
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("Select a scene object");
        ImGui::PopStyleColor();
    }
    if (ImGui::CollapsingHeader("Rendering"))
        drawRenderingSettings();
}

void Editor::drawAnimation(Object& object, const ModelScene& scene)
{
    ImGui::SeparatorText("Animation");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::BeginCombo("##AnimationClip", scene.clips[object.clip].name.c_str()))
    {
        for (size_t i = 0; i < scene.clips.size(); ++i)
        {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(scene.clips[i].name.c_str(), object.clip == i))
            {
                object.clip = i;
                object.animationTime = 0.0f;
                object.playing = false;
                evaluatePose(scene, scene.clips[i], object.animationTime, object.pose);
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }

    const auto& clip = scene.clips[object.clip];
    if (ImGui::Button(object.playing ? "Pause" : "Play"))
    {
        object.playing = !object.playing && clip.duration > 0.0f;
        if (object.playing && object.animationTime >= clip.duration)
            object.animationTime = 0.0f;
        evaluatePose(scene, clip, object.animationTime, object.pose);
    }
    ImGui::SameLine();
    if (ImGui::Button("Reset"))
    {
        object.playing = false;
        object.animationTime = 0.0f;
        object.pose.world.clear();
    }
    if (clip.duration <= 0.0f)
        return;
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::SliderFloat("##AnimationTime", &object.animationTime, 0.0f, clip.duration, "%.2f s",
                           ImGuiSliderFlags_AlwaysClamp))
    {
        object.playing = false;
        evaluatePose(scene, clip, object.animationTime, object.pose);
    }
}

std::optional<size_t> Editor::pickObject(const EditorViewport& view, glm::vec2 mouse) const
{
    const auto ray = view.ray(mouse);
    float nearest = std::numeric_limits<float>::infinity();
    std::optional<size_t> picked;
    for (size_t i = 0; i < objects_.size(); ++i)
    {
        const auto& object = objects_[i];
        const auto& bounds =
            object.pose.world.empty() ? assets_[object.asset].model.bounds : object.pose.bounds;
        if (const auto distance = hitBounds(ray, bounds, object.transform());
            distance && *distance < nearest)
        {
            nearest = *distance;
            picked = i;
        }
    }
    return picked;
}

void Editor::frame(float deltaTime)
{
    syncOverlay();
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    const float uiScale = updateStyle();
    ImGui::NewFrame();
    pollImport();
    for (auto& object : objects_)
        if (object.playing)
        {
            const auto& scene = *assets_[object.asset].model.scene;
            const auto& clip = scene.clips[object.clip];
            object.animationTime = std::fmod(object.animationTime + deltaTime, clip.duration);
            evaluatePose(scene, clip, object.animationTime, object.pose);
        }
    const auto& io = ImGui::GetIO();
    const float width = std::max(io.DisplaySize.x, 1.0f);
    const float height = std::max(io.DisplaySize.y, 1.0f);
    const float gap = std::min(10.0f * uiScale, width * 0.025f);
    const float left =
        std::min(std::clamp(width * 0.18f, 175.0f * uiScale, 300.0f * uiScale), width * 0.24f);
    const float right =
        std::min(std::clamp(width * 0.23f, 225.0f * uiScale, 360.0f * uiScale), width * 0.32f);
    const float bottom =
        std::min(std::clamp(height * 0.25f, 135.0f * uiScale, 280.0f * uiScale), height * 0.46f);
    const float topHeight = std::max(height - bottom - gap * 3.0f, 1.0f);
    const ImVec2 viewStart(left + gap * 2.0f, gap);
    const ImVec2 viewSize(std::max(width - left - right - gap * 4.0f, 1.0f), topHeight);
    const ImVec2 viewEnd(viewStart.x + viewSize.x, viewStart.y + viewSize.y);
    const auto scale = io.DisplayFramebufferScale;
    const VkRect2D viewport{{int32_t(viewStart.x * scale.x), int32_t(viewStart.y * scale.y)},
                            {uint32_t(std::max(viewSize.x * scale.x, 1.0f)),
                             uint32_t(std::max(viewSize.y * scale.y, 1.0f))}};
    const float aspect = float(viewport.extent.width) / float(viewport.extent.height);
    const float tanHalfFov = glm::tan(glm::radians(VulkanRenderer::verticalFovDegrees * 0.5f));
    const bool hovered =
        ImGui::IsMouseHoveringRect(viewStart, viewEnd, false) && !io.WantCaptureMouse;
    const bool wasNavigating = camera_.navigating();
    camera_.update(window_, deltaTime, 2.0f * tanHalfFov / viewSize.y, io.MouseWheel,
                   (!hovered && !wasNavigating) || gizmo_.dragging(), io.WantCaptureKeyboard);
    EditorViewport view{camera_.view(),
                        {viewStart.x, viewStart.y},
                        {viewSize.x, viewSize.y},
                        aspect,
                        tanHalfFov,
                        camera_.nearPlane(),
                        uiScale};
    const bool gizmoInput = hovered && !wasNavigating && !camera_.navigating() && !io.AppFocusLost;
    const auto previousSelection = selectedObject_;
    const glm::vec2 mouse(io.MousePos.x, io.MousePos.y);
    constexpr auto leftButton = ImGuiMouseButton_Left;
    if (pickPress_)
    {
        const bool click = gizmoInput && !gizmo_.dragging() &&
                           glm::distance(mouse, *pickPress_) <= io.MouseDragThreshold;
        if (click && ImGui::IsMouseReleased(leftButton))
            selectedObject_ = pickObject(view, mouse);
        if (!click || !ImGui::IsMouseDown(leftButton))
            pickPress_.reset();
    }

    if (beginPanel("Scene", {gap, gap}, {left, topHeight}))
        drawScene(aspect);
    ImGui::End();
    if (beginPanel("Assets", {gap, topHeight + gap * 2.0f},
                   {std::max(width - gap * 2.0f, 1.0f), bottom}))
        drawAssets(aspect);
    ImGui::End();
    view.view = camera_.view();
    view.nearPlane = camera_.nearPlane();

    if (objects_.empty())
    {
        constexpr const char* hint = "Add a model from Assets";
        const auto size = ImGui::CalcTextSize(hint);
        if (size.x < viewSize.x)
            ImGui::GetBackgroundDrawList()->AddText({viewStart.x + (viewSize.x - size.x) * 0.5f,
                                                     viewStart.y + (viewSize.y - size.y) * 0.5f},
                                                    ImGui::GetColorU32(ImGuiCol_TextDisabled),
                                                    hint);
    }
    const auto modelSelection = selectedObject_;
    if (modelSelection != previousSelection)
        gizmo_.endDrag();
    gizmo_.updateTool(gizmoInput);
    if (modelSelection)
    {
        auto& object = objects_[*modelSelection];
        gizmo_.edit(view, gizmoInput, object.position, object.rotation, object.scale);
    }
    if (gizmoInput && !gizmo_.dragging() && ImGui::IsMouseClicked(leftButton))
        pickPress_ = mouse;
    if (beginPanel("Details", {width - right - gap, gap}, {right, topHeight}))
        drawDetails();
    ImGui::End();
    drawImportNotification(width - gap * 2.0f, height - gap * 2.0f, uiScale);
    ImGui::Render();
    std::vector<ModelInstance> scene;
    scene.reserve(objects_.size());
    for (size_t i = 0; i < objects_.size(); ++i)
    {
        const auto& object = objects_[i];
        scene.push_back({assets_[object.asset].model, object.transform(), modelSelection == i,
                         object.pose.world.empty() ? nullptr : &object.pose,
                         object.materialVariant});
    }
    renderer_.draw(scene, view.view, camera_.position(), camera_.nearPlane(), viewport,
                   [&](VkCommandBuffer command)
                   {
                       const auto target = renderer_.overlayTarget();
                       if (target.format == overlay_.format &&
                           target.imageCount == overlay_.imageCount)
                       {
                           auto queueLock = renderer_.lockQueues();
                           ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), command);
                       }
                   });
}

void Editor::drawRenderingSettings()
{
    auto& settings = renderer_.settings;
    const float fps = ImGui::GetIO().Framerate;
    ImGui::TextWrapped("%.1f FPS / %.2f ms", fps, 1000.0f / std::max(fps, 1.0f));
    float exposureStops = std::log2(settings.exposure);
    if (drawPropertySlider("Exposure (stops)", exposureStops, -14.0f, 3.0f, "%+.1f"))
        settings.exposure = std::exp2(exposureStops);
    drawPropertyCheckbox("MSAA", settings.msaa);
    drawPropertyCheckbox("Sky background", settings.environmentBackground);
    drawPropertySlider("Sun intensity", settings.sunIntensity, 0.0f, 10.0f, "%.2f");
    ImGui::Separator();
    drawPropertyCheckbox("Bloom", settings.bloom);
    ImGui::BeginDisabled(!settings.bloom);
    drawPropertySlider("Strength", settings.bloomStrength, 0.0f, 1.0f, "%.3f");
    drawPropertySlider("Threshold", settings.bloomThreshold, 0.0f, 10.0f, "%.3f");
    ImGui::EndDisabled();
    drawPropertyCheckbox("Emissive", settings.emissive);
    ImGui::BeginDisabled(!settings.emissive);
    drawPropertySlider("Emissive multiplier", settings.emissiveStrength, 0.0f, 20.0f, "%.2f");
    ImGui::EndDisabled();
    drawPropertyCheckbox("Diffuse IBL", settings.diffuseIbl);
    ImGui::BeginDisabled(!settings.diffuseIbl);
    drawPropertySlider("Diffuse strength", settings.diffuseIblStrength, 0.0f, 3.0f, "%.3f");
    ImGui::EndDisabled();
    drawPropertyCheckbox("Specular IBL", settings.specularIbl);
    ImGui::BeginDisabled(!settings.specularIbl);
    drawPropertySlider("Specular strength", settings.specularIblStrength, 0.0f, 3.0f, "%.3f");
    ImGui::EndDisabled();
    drawPropertyCheckbox("Material AO", settings.ambientOcclusion);
    drawPropertyCheckbox("Shadows", settings.shadows);
    ImGui::BeginDisabled(!settings.shadows);
    drawPropertyCheckbox("Shadow PCF", settings.shadowPcf);
    ImGui::SetItemTooltip("Filter directional, point, and spot shadows.");
    drawPropertySlider("Shadow bias", settings.shadowBias, 0.0f, 0.05f, "%.4f");
    ImGui::SetItemTooltip("Shadow offset for all light types, in scene units.");
    ImGui::BeginDisabled(!settings.shadowPcf);
    drawPropertySlider("Shadow filter radius", settings.shadowFilterRadius, 0.0f, 4.0f, "%.2f");
    ImGui::SetItemTooltip("PCF sampling radius for all light types, in approximate shadow-map texels.");
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    if (ImGui::Button("Reset##Rendering"))
        settings = {};
}
