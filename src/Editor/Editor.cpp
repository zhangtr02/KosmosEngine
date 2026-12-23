#include "Editor.h"
#include "Scene/SceneQuery.h"
#include "Scene/Systems/CameraSystem.h"

#include <GLFW/glfw3.h>
#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>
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
    style.Colors[ImGuiCol_MenuBarBg] = style.Colors[ImGuiCol_TitleBg];
    style.Colors[ImGuiCol_Border] = {0.055f, 0.065f, 0.085f, 1.0f};
    style.Colors[ImGuiCol_FrameBg] = {0.034f, 0.044f, 0.060f, 1.0f};
    style.Colors[ImGuiCol_Button] = {0.052f, 0.073f, 0.105f, 1.0f};
    style.Colors[ImGuiCol_Header] = style.Colors[ImGuiCol_Button];
    style.ScaleAllSizes(scale);
    ImGui::GetStyle() = style;
    appliedScale_ = scale;
    return scale;
}

void Editor::createCamera()
{
    const auto camera = activeView();
    createEntity("Camera",
                 [&](Entity entity)
                 {
                     CameraSystem::attach(scene_, entity, camera);
                     if (scene_.components<CameraComponent>().size() == 1)
                         scene_.setMainCamera(entity);
                 });
}

void Editor::createLight(LightComponent light)
{
    const bool spot = light.type == LightComponent::Type::Spot;
    createEntity(
        spot ? "Spot Light" : "Point Light",
        [&](Entity entity)
        {
            const auto camera = activeView();
            auto frame = glm::inverse(camera.view);
            const Ray ray{camera.position, -glm::vec3(frame[2])};
            const float nearPlane = camera.settings.nearPlane;
            const float distance = SceneQuery::raycastBounds(scene_, ray, nearPlane);
            Transform local;
            local.position = ray.at(2.0f);
            if (std::isfinite(distance))
            {
                // Lift toward camera-up and back toward the eye. Aim local -Z at the hit.
                const float halfFov = glm::radians(camera.settings.verticalFovDegrees * 0.5f);
                const float offset = std::min({0.4f * light.range, 0.25f * (distance - nearPlane),
                                               0.6f * distance * std::tan(halfFov)});
                local.position =
                    ray.at(distance) + glm::normalize(glm::vec3(frame[1] + frame[2])) * offset;
                frame = glm::rotate(frame, glm::radians(-45.0f), glm::vec3(1, 0, 0));
            }
            if (spot)
            {
                Transform pose;
                if (pose.setMatrix(glm::dmat4(frame)))
                    local.rotation = pose.rotation;
            }
            scene_.add<LightComponent>(entity, light);
            scene_.transforms().setLocal(entity, local);
        });
}

bool Editor::createEntity(const std::string& baseName, const std::function<void(Entity)>& setup)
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
        const auto entity = scene_.create(std::move(name));
        try
        {
            if (setup)
                setup(entity);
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

bool Editor::frame(float deltaTime)
{
    syncOverlay();
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    const float uiScale = updateStyle();
    ImGui::NewFrame();
    pollImport();
    if (selected_ && !scene_.entities().isAlive(selected_))
        selected_ = {};
    if (previewCamera_ && !scene_.tryGet<CameraComponent>(previewCamera_))
        previewCamera({});
    const bool wasPlaying = engine_.playSession() != nullptr;
    if (!drawFileMenu())
    {
        ImGui::EndFrame();
        return false;
    }
    const bool wasDirty = dirty_;
    const bool opening = !openingScene_.empty();
    // Show the exact loaded or restored pose before advancing the new scene.
    const bool switching = wasPlaying != (engine_.playSession() != nullptr);
    if (!sceneJustLoaded_ && !switching)
        engine_.update(deltaTime);
    sceneJustLoaded_ = false;
    if (engine_.playSession() && !engine_.activeScene().mainCamera())
        engine_.stopPlay();
    const auto* play = engine_.playSession();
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
        camera_.frameModel(bounds.center(), std::max(bounds.radius(), 0.00001f), aspect);
        focusScene_ = false;
    }
    const float tanHalfFov = glm::tan(glm::radians(camera_.settings.verticalFovDegrees * 0.5f));
    const bool hovered =
        !opening && ImGui::IsMouseHoveringRect(viewStart, viewEnd, false) && !io.WantCaptureMouse;
    const bool wasNavigating = flight_.navigating();
    if (!play && !switching)
        updateNavigation(deltaTime, viewSize.y, hovered);
    const bool gizmoInput = !play && !switching && !previewCamera_ && hovered && !wasNavigating &&
                            !flight_.navigating() && !io.AppFocusLost;
    const auto previousSelection = selected_;
    std::optional<VkOffset2D> pickPixel;
    if (!play && !switching)
        pickPixel = updatePicking(gizmoInput, viewport);

    ImGui::BeginDisabled(opening || play);
    const float performanceHeight = std::min(topHeight * 0.65f, ImGui::GetFontSize() * 22.0f);
    const float sceneHeight = std::max(topHeight - performanceHeight - gap, 1.0f);
    if (beginPanel("Scene", {gap, top + gap}, {left, sceneHeight},
                   ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_MenuBar))
        drawScenePanel(aspect);
    ImGui::End();
    ImGui::EndDisabled();
    if (beginPanel("Performance", {gap, top + sceneHeight + 2.0f * gap}, {left, performanceHeight}))
        drawPerformancePanel();
    ImGui::End();
    ImGui::BeginDisabled(opening || play);
    if (beginPanel("Assets", {gap, top + topHeight + gap * 2.0f},
                   {std::max(width - gap * 2.0f, 1.0f), bottom}))
        drawAssetsPanel(aspect);
    ImGui::End();
    ImGui::EndDisabled();
    if (selected_ && gizmoInput && !gizmo_.dragging() && !io.WantCaptureKeyboard &&
        io.KeyMods == ImGuiMod_None && ImGui::IsKeyPressed(ImGuiKey_F, false))
        focusEntity(selected_, aspect);
    EditorViewport view{camera_.view(),
                        {viewStart.x, viewStart.y},
                        {viewSize.x, viewSize.y},
                        aspect,
                        tanHalfFov,
                        camera_.settings.nearPlane,
                        uiScale};

    if (!play)
    {
        if (!previewCamera_ && scene_.components<ModelComponent>().empty() && !selected_)
        {
            constexpr const char* hint = "Add a model from Assets";
            const auto size = ImGui::CalcTextSize(hint);
            if (size.x < viewSize.x)
                ImGui::GetBackgroundDrawList()->AddText(
                    {viewStart.x + (viewSize.x - size.x) * 0.5f,
                     viewStart.y + (viewSize.y - size.y) * 0.5f},
                    ImGui::GetColorU32(ImGuiCol_TextDisabled), hint);
        }
        if (selected_ != previousSelection)
            gizmo_.endDrag();
        drawCameraPreview(view);
        gizmo_.updateTool(gizmoInput, canScaleSelection());
        if (selected_ && !previewCamera_)
        {
            if (!scene_.tryGet<CameraComponent>(selected_))
                gizmo_.drawHint(view);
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
    }
    bool editingLightAngle = false;
    ImGui::BeginDisabled(opening);
    if (beginPanel("Details", {width - right - gap, top + gap}, {right, topHeight}))
    {
        if (play)
            drawPlayDetails(*play);
        else
            drawDetailsPanel(editingLightAngle);
    }
    ImGui::End();
    ImGui::EndDisabled();
    if (!play && !previewCamera_)
    {
        const bool input = gizmoInput && !gizmo_.dragging();
        const auto light = drawLightGizmos(view, input, editingLightAngle);
        const auto camera = drawCameraGizmos(view, input);
        if ((camera || light) && pickPixel)
        {
            // Consume the icon click before requesting a GPU readback.
            selected_ = camera ? camera : light;
            pickPixel.reset();
        }
    }
    if (dirty_ != wasDirty)
        updateTitle();
    drawImportNotification(width - gap * 2.0f, top + height - gap * 2.0f, uiScale);
    ImGui::Render();
    renderScene(viewport, pickPixel);
    return true;
}
