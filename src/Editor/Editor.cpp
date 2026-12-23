#include "Editor.h"
#include "Scene/SceneQuery.h"

#include <GLFW/glfw3.h>
#include <algorithm>
#include <cmath>
#include <glm/matrix.hpp>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>
#include <limits>
#include <stdexcept>
#include <utility>

namespace
{
bool beginPanel(const char* title, ImVec2 position, ImVec2 size, ImGuiWindowFlags flags = 0)
{
    ImGui::SetNextWindowPos(position);
    ImGui::SetNextWindowSize(size);
    return ImGui::Begin(title, nullptr,
                        flags | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                            ImGuiWindowFlags_NoBringToFrontOnFocus);
}

Transform lightTransform(const Scene& scene, const EditorCamera& camera,
                         const LightComponent& light)
{
    const auto frame = glm::inverse(camera.view());
    const Ray ray{camera.position(), -glm::vec3(frame[2])};
    const float distance = SceneQuery::raycastBounds(scene, ray, camera.nearPlane());
    Transform local;
    const auto pose = camera.pose();
    float pitch = pose.pitch;
    if (std::isfinite(distance))
    {
        // Lift toward camera-up and back toward the eye. Aim local -Z at the hit.
        const float halfFov = glm::radians(scene.rendering.verticalFovDegrees * 0.5f);
        const float offset = std::min({0.4f * light.range, 0.25f * (distance - camera.nearPlane()),
                                       0.6f * distance * std::tan(halfFov)});
        local.position = ray.at(distance) + glm::normalize(glm::vec3(frame[1] + frame[2])) * offset;
        pitch -= 45.0f;
    }
    else
        local.position = ray.at(2.0f);
    if (light.type == LightComponent::Type::Spot)
        local.rotation = {pitch, -pose.yaw - 90.0f, 0.0f};
    return local;
}
} // namespace

Editor::Editor(GLFWwindow* window, Engine& engine)
    : window_(window), engine_(engine), renderer_(engine.renderer()), assets_(engine.assets()),
      assetLoader_(engine.assetLoader()), scene_(engine.scene())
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
        updateTitle();
    }
    catch (...)
    {
        destroyOverlay();
        throw;
    }
}

Editor::~Editor()
{
    assetLoader_.cancel();
    destroyOverlay();
}

void Editor::destroyOverlay()
{
    // The runtime may still be finishing a canceled upload on the same queue.
    auto queueLock = renderer_.lockQueues();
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

bool Editor::createEntity(const std::string& baseName, std::optional<ModelHandle> model,
                          std::optional<LightComponent> light)
{
    try
    {
        auto name = baseName;
        const auto inUse = [&](const auto& entry)
        {
            return entry.second == name;
        };
        for (int suffix = 2; std::ranges::any_of(scene_.entities(), inUse); ++suffix)
            name = baseName + " (" + std::to_string(suffix) + ")";
        const auto local = light ? lightTransform(scene_, camera_, *light) : Transform{};
        const auto entity = scene_.create(std::move(name));
        try
        {
            if (model)
                scene_.add<ModelComponent>(entity, std::move(*model));
            if (light)
            {
                scene_.add<LightComponent>(entity, *light);
                scene_.transforms().setLocal(entity, local);
            }
        }
        catch (...)
        {
            scene_.destroy(entity);
            throw;
        }
        selected_ = entity;
        dirty_ = true;
        error_.clear();
        return true;
    }
    catch (const std::exception& error)
    {
        error_ = error.what();
        return false;
    }
}

float Editor::navigationDistance() const
{
    float distance = std::numeric_limits<float>::infinity();
    for (const auto& [entity, model] : scene_.components<ModelComponent>())
    {
        // Measure in the object's oriented frame, with scale baked into the bounds.
        const auto world = scene_.transforms().world(entity);
        const auto scale =
            glm::vec3(glm::length(world[0]), glm::length(world[1]), glm::length(world[2]));
        const auto bounds = model.bounds().scaled(scale);
        const auto eye =
            glm::vec3(glm::inverse(world) * glm::vec4(camera_.position(), 1.0f)) * scale;
        // Keep moving inside the box, but cap the influence of very large scenes.
        distance = std::min(distance, bounds.distanceTo(eye) + std::min(bounds.radius(), 10.0f));
    }
    return std::isfinite(distance) ? std::max(distance, 0.0001f) : 2.0f;
}

void Editor::focusEntity(Entity entity, float aspect)
{
    const auto& transforms = scene_.transforms();
    const auto world = transforms.world(entity);
    const auto* model = scene_.tryGet<ModelComponent>(entity);
    if (!model)
    {
        camera_.frameModel(glm::vec3(world[3]), 1.0f, aspect, scene_.rendering.verticalFovDegrees);
        selected_ = entity;
        return;
    }
    const auto& bounds = model->bounds();
    const auto center = glm::vec3(world * glm::vec4(bounds.center(), 1.0f));
    // A detached object can still carry shear from its former parent.
    const auto& local = transforms.local(entity);
    const bool useWorldBounds = transforms.parent(entity) || glm::length(local.skew) > 0.00001f;
    const float radius =
        useWorldBounds ? bounds.transformed(world).radius() : bounds.scaled(local.scale).radius();
    camera_.frameModel(center, std::max(radius, 0.00001f), aspect,
                       scene_.rendering.verticalFovDegrees);
    selected_ = entity;
}

std::optional<VkOffset2D> Editor::updatePicking(bool gizmoInput, VkRect2D viewport)
{
    const auto& io = ImGui::GetIO();
    const auto scale = io.DisplayFramebufferScale;
    if (const auto id = renderer_.takePickResult())
    {
        const Entity hit{*id};
        selected_ = scene_.entities().isAlive(hit) ? hit : Entity{};
    }
    std::optional<VkOffset2D> pickPixel;
    const glm::vec2 mouse(io.MousePos.x, io.MousePos.y);
    constexpr auto leftButton = ImGuiMouseButton_Left;
    // A drag, text edit or popup gets the first Escape.
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !gizmo_.dragging() &&
        !io.WantCaptureKeyboard && !ImGui::IsAnyItemActive() &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup))
    {
        selected_ = {};
        pickPress_.reset();
    }
    if (pickPress_)
    {
        const bool click = gizmoInput && !gizmo_.dragging() &&
                           glm::distance(mouse, *pickPress_) <= io.MouseDragThreshold;
        if (click && ImGui::IsMouseReleased(leftButton))
            pickPixel = VkOffset2D{int32_t(mouse.x * scale.x) - viewport.offset.x,
                                   int32_t(mouse.y * scale.y) - viewport.offset.y};
        if (!click || !ImGui::IsMouseDown(leftButton))
            pickPress_.reset();
    }
    return pickPixel;
}

bool Editor::frame(float deltaTime)
{
    syncOverlay();
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    const float uiScale = updateStyle();
    ImGui::NewFrame();
    pollImport();
    if (!drawFileMenu())
    {
        ImGui::EndFrame();
        return false;
    }
    const bool wasDirty = dirty_;
    const bool opening = !openingScene_.empty();
    // Show the saved animation time on the first frame, even with a saved camera pose.
    if (!sceneJustLoaded_)
        engine_.update(deltaTime);
    sceneJustLoaded_ = false;
    const auto& io = ImGui::GetIO();
    const float width = std::max(io.DisplaySize.x, 1.0f);
    const float top = ImGui::GetFrameHeight();
    const float height = std::max(io.DisplaySize.y - top, 1.0f);
    const float gap = std::min(10.0f * uiScale, width * 0.025f);
    const float left =
        std::min(std::clamp(width * 0.18f, 175.0f * uiScale, 300.0f * uiScale), width * 0.24f);
    const float right =
        std::min(std::clamp(width * 0.23f, 225.0f * uiScale, 360.0f * uiScale), width * 0.32f);
    const float bottom =
        std::min(std::clamp(height * 0.25f, 135.0f * uiScale, 280.0f * uiScale), height * 0.46f);
    const float topHeight = std::max(height - bottom - gap * 3.0f, 1.0f);
    const ImVec2 viewStart(left + gap * 2.0f, top + gap);
    const ImVec2 viewSize(std::max(width - left - right - gap * 4.0f, 1.0f), topHeight);
    const ImVec2 viewEnd(viewStart.x + viewSize.x, viewStart.y + viewSize.y);
    const auto scale = io.DisplayFramebufferScale;
    const VkRect2D viewport{{int32_t(viewStart.x * scale.x), int32_t(viewStart.y * scale.y)},
                            {uint32_t(std::max(viewSize.x * scale.x, 1.0f)),
                             uint32_t(std::max(viewSize.y * scale.y, 1.0f))}};
    const float aspect = float(viewport.extent.width) / float(viewport.extent.height);
    if (focusScene_)
    {
        const auto bounds = SceneQuery::bounds(scene_);
        camera_.frameModel(bounds.center(), std::max(bounds.radius(), 0.00001f), aspect,
                           scene_.rendering.verticalFovDegrees);
        focusScene_ = false;
    }
    const float tanHalfFov = glm::tan(glm::radians(scene_.rendering.verticalFovDegrees * 0.5f));
    const bool hovered =
        !opening && ImGui::IsMouseHoveringRect(viewStart, viewEnd, false) && !io.WantCaptureMouse;
    const bool wasNavigating = camera_.navigating();
    camera_.update(window_, deltaTime, navigationDistance(), 2.0f * tanHalfFov / viewSize.y,
                   io.MouseWheel, (!hovered && !wasNavigating) || gizmo_.dragging(),
                   io.WantCaptureKeyboard || io.KeyCtrl || opening);
    EditorViewport view{camera_.view(),
                        {viewStart.x, viewStart.y},
                        {viewSize.x, viewSize.y},
                        aspect,
                        tanHalfFov,
                        camera_.nearPlane(),
                        uiScale};
    const bool gizmoInput = hovered && !wasNavigating && !camera_.navigating() && !io.AppFocusLost;
    const auto previousSelection = selected_;
    auto pickPixel = updatePicking(gizmoInput, viewport);

    ImGui::BeginDisabled(opening);
    const float performanceHeight = std::min(topHeight * 0.65f, ImGui::GetFontSize() * 22.0f);
    const float sceneHeight = std::max(topHeight - performanceHeight - gap, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_MenuBarBg, ImGui::GetStyleColorVec4(ImGuiCol_TitleBg));
    if (beginPanel("Scene", {gap, top + gap}, {left, sceneHeight},
                   ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_MenuBar))
        drawScenePanel(aspect);
    ImGui::End();
    ImGui::PopStyleColor();
    if (beginPanel("Performance", {gap, top + sceneHeight + 2.0f * gap}, {left, performanceHeight}))
        drawPerformancePanel();
    ImGui::End();
    if (beginPanel("Assets", {gap, top + topHeight + gap * 2.0f},
                   {std::max(width - gap * 2.0f, 1.0f), bottom}))
        drawAssetsPanel(aspect);
    ImGui::End();
    if (selected_ && gizmoInput && !gizmo_.dragging() && !io.WantCaptureKeyboard &&
        io.KeyMods == ImGuiMod_None && ImGui::IsKeyPressed(ImGuiKey_F, false))
        focusEntity(selected_, aspect);
    view.view = camera_.view();
    view.nearPlane = camera_.nearPlane();

    if (scene_.components<ModelComponent>().empty() && !selected_)
    {
        constexpr const char* hint = "Add a model from Assets";
        const auto size = ImGui::CalcTextSize(hint);
        if (size.x < viewSize.x)
            ImGui::GetBackgroundDrawList()->AddText({viewStart.x + (viewSize.x - size.x) * 0.5f,
                                                     viewStart.y + (viewSize.y - size.y) * 0.5f},
                                                    ImGui::GetColorU32(ImGuiCol_TextDisabled),
                                                    hint);
    }
    if (selected_ != previousSelection)
        gizmo_.endDrag();
    gizmo_.updateTool(gizmoInput);
    if (selected_)
    {
        auto& transforms = scene_.transforms();
        // Work in parent space so edits write directly to the local transform.
        auto parentView = view;
        parentView.view *= transforms.world(transforms.parent(selected_));
        auto local = transforms.local(selected_);
        gizmo_.edit(parentView, gizmoInput, local.position, local.rotation, local.scale);
        if (transforms.setLocal(selected_, local))
            dirty_ = true;
    }
    if (gizmoInput && !gizmo_.dragging() && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        pickPress_ = glm::vec2(io.MousePos.x, io.MousePos.y);
    bool editingLightAngle = false;
    if (beginPanel("Details", {width - right - gap, top + gap}, {right, topHeight}))
        drawDetailsPanel(editingLightAngle);
    ImGui::End();
    ImGui::EndDisabled();
    const auto light = drawLightGizmos(view, gizmoInput && !gizmo_.dragging(), editingLightAngle);
    if (light && pickPixel)
    {
        // Consume the same click as model picking, before any GPU readback is requested.
        selected_ = light;
        pickPixel.reset();
    }
    if (dirty_ != wasDirty)
        updateTitle();
    drawImportNotification(width - gap * 2.0f, top + height - gap * 2.0f, uiScale);
    ImGui::Render();
    renderScene(viewport, pickPixel);
    return true;
}

void Editor::renderScene(VkRect2D viewport, std::optional<VkOffset2D> pickPixel)
{
    engine_.render(
        camera_.view(), camera_.position(), camera_.nearPlane(), viewport, selected_,
        [&](VkCommandBuffer command)
        {
            const auto target = renderer_.overlayTarget();
            if (target.format == overlay_.format && target.imageCount == overlay_.imageCount)
            {
                auto queueLock = renderer_.lockQueues();
                ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), command);
            }
        },
        pickPixel);
}
