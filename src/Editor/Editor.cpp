#include "Editor.h"

#include <GLFW/glfw3.h>
#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>
#include <limits>
#include <stdexcept>
#include <utility>

namespace
{
bool beginPanel(const char* title, ImVec2 position, ImVec2 size)
{
    ImGui::SetNextWindowPos(position);
    ImGui::SetNextWindowSize(size);
    return ImGui::Begin(title, nullptr,
                        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                            ImGuiWindowFlags_NoBringToFrontOnFocus);
}
} // namespace

Editor::Editor(GLFWwindow* window, Renderer& renderer) : window_(window), renderer_(renderer)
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
        Object object{asset};
        const auto& scene = *assets_[asset].model.scene;
        const auto clip = std::ranges::find_if(scene.clips,
                                               [](const AnimationClip& clip)
                                               {
                                                   return clip.duration > 0.0f;
                                               });
        if (clip != scene.clips.end())
        {
            object.clip = static_cast<size_t>(clip - scene.clips.begin());
            object.playing = true;
            evaluatePose(scene, *clip, object.animationTime, object.pose);
        }
        objects_.push_back(std::move(object));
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

const Aabb& Editor::boundsOf(const Object& object) const
{
    return object.pose.world.empty() ? assets_[object.asset].model.bounds : object.pose.bounds;
}

float Editor::navigationDistance() const
{
    if (objects_.empty())
        return 2.0f;

    float distance = std::numeric_limits<float>::infinity();
    for (const auto& object : objects_)
    {
        const auto bounds = boundsOf(object).scaled(object.scale);
        // Measure the gap to the oriented box in world units, even with non-uniform scale.
        const auto rotation = glm::quat(glm::radians(object.rotation));
        const auto eye = glm::conjugate(rotation) * (camera_.position() - object.position);
        // Keep moving inside the box, but cap the influence of very large scenes.
        distance = std::min(distance, bounds.distanceTo(eye) + std::min(bounds.radius(), 10.0f));
    }
    return std::max(distance, 0.0001f);
}

void Editor::frameObject(size_t index, float aspect)
{
    const auto& object = objects_[index];
    const auto& bounds = boundsOf(object);
    const auto center = bounds.center();
    const float radius = std::max(bounds.scaled(object.scale).radius(), 0.00001f);
    camera_.frameModel(glm::vec3(object.transform() * glm::vec4(center, 1.0f)), radius, aspect,
                       renderer_.settings.verticalFovDegrees);
    selectedObject_ = index;
}

void Editor::updateAnimations(float deltaTime)
{
    for (auto& object : objects_)
        if (object.playing)
        {
            const auto& scene = *assets_[object.asset].model.scene;
            const auto& clip = scene.clips[object.clip];
            object.animationTime = std::fmod(object.animationTime + deltaTime, clip.duration);
            evaluatePose(scene, clip, object.animationTime, object.pose);
        }
}

std::optional<VkOffset2D> Editor::updatePicking(bool gizmoInput, VkRect2D viewport)
{
    const auto& io = ImGui::GetIO();
    const auto scale = io.DisplayFramebufferScale;
    // Consume the previous frame's one-based instance ID before the scene list can change.
    if (const auto id = renderer_.takePickResult())
    {
        selectedObject_.reset();
        if (*id && *id <= objects_.size())
            selectedObject_ = *id - 1;
    }
    std::optional<VkOffset2D> pickPixel;
    const glm::vec2 mouse(io.MousePos.x, io.MousePos.y);
    constexpr auto leftButton = ImGuiMouseButton_Left;
    // A drag, text edit or popup gets the first Escape.
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !gizmo_.dragging() &&
        !io.WantCaptureKeyboard && !ImGui::IsAnyItemActive() &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup))
    {
        selectedObject_.reset();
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

void Editor::frame(float deltaTime)
{
    syncOverlay();
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    const float uiScale = updateStyle();
    ImGui::NewFrame();
    pollImport();
    updateAnimations(deltaTime);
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
    const float tanHalfFov = glm::tan(glm::radians(renderer_.settings.verticalFovDegrees * 0.5f));
    const bool hovered =
        ImGui::IsMouseHoveringRect(viewStart, viewEnd, false) && !io.WantCaptureMouse;
    const bool wasNavigating = camera_.navigating();
    camera_.update(window_, deltaTime, navigationDistance(), 2.0f * tanHalfFov / viewSize.y,
                   io.MouseWheel, (!hovered && !wasNavigating) || gizmo_.dragging(),
                   io.WantCaptureKeyboard);
    EditorViewport view{camera_.view(),
                        {viewStart.x, viewStart.y},
                        {viewSize.x, viewSize.y},
                        aspect,
                        tanHalfFov,
                        camera_.nearPlane(),
                        uiScale};
    const bool gizmoInput = hovered && !wasNavigating && !camera_.navigating() && !io.AppFocusLost;
    const auto previousSelection = selectedObject_;
    const auto pickPixel = updatePicking(gizmoInput, viewport);

    const float performanceHeight = std::min(topHeight * 0.65f, ImGui::GetFontSize() * 22.0f);
    const float sceneHeight = std::max(topHeight - performanceHeight - gap, 1.0f);
    if (beginPanel("Scene", {gap, gap}, {left, sceneHeight}))
        drawScene(aspect);
    ImGui::End();
    if (beginPanel("Performance", {gap, sceneHeight + 2.0f * gap}, {left, performanceHeight}))
        drawPerformance();
    ImGui::End();
    if (beginPanel("Assets", {gap, topHeight + gap * 2.0f},
                   {std::max(width - gap * 2.0f, 1.0f), bottom}))
        drawAssets(aspect);
    ImGui::End();
    if (selectedObject_ && gizmoInput && !gizmo_.dragging() && !io.WantCaptureKeyboard &&
        io.KeyMods == ImGuiMod_None && ImGui::IsKeyPressed(ImGuiKey_F, false))
        frameObject(*selectedObject_, aspect);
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
    if (gizmoInput && !gizmo_.dragging() && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        pickPress_ = glm::vec2(io.MousePos.x, io.MousePos.y);
    if (beginPanel("Details", {width - right - gap, gap}, {right, topHeight}))
        drawDetails();
    ImGui::End();
    drawImportNotification(width - gap * 2.0f, height - gap * 2.0f, uiScale);
    ImGui::Render();
    renderScene(viewport, pickPixel);
}

void Editor::renderScene(VkRect2D viewport, std::optional<VkOffset2D> pickPixel)
{
    std::vector<ModelInstance> scene;
    scene.reserve(objects_.size());
    for (size_t i = 0; i < objects_.size(); ++i)
    {
        const auto& object = objects_[i];
        scene.push_back({assets_[object.asset].model, object.transform(), selectedObject_ == i,
                         object.pose.world.empty() ? nullptr : &object.pose,
                         object.materialVariant});
    }
    renderer_.draw(
        scene, camera_.view(), camera_.position(), camera_.nearPlane(), viewport,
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
