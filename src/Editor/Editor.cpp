#include "Editor.h"
#include "Assets/AssetPath.h"
#include "Core/ResourcePath.h"
#include "Editor/Notifications/NotificationView.h"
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
constexpr float fontSize = 14.0f;

void loadFonts()
{
    auto& atlas = *ImGui::GetIO().Fonts;
    ImFontConfig text;
    text.SizePixels = fontSize;
    text.PixelSnapH = true;
    atlas.AddFontDefaultVector(&text);

    // Lucide uses the entire em square above the baseline. Align it with the text line.
    ImFontConfig icons;
    icons.MergeMode = true;
    icons.GlyphOffset.y = 4.0f;
    const auto font = pathUtf8(executableDirectory() / "assets/lucide.ttf");
    if (!atlas.AddFontFromFileTTF(font.c_str(), 16.0f, &icons))
        throw std::runtime_error("Load Lucide icon font");
}

struct PanelRect
{
    ImVec2 origin, size;
};

struct EditorLayout
{
    PanelRect scene, performance, viewport, assets, details;
};

EditorLayout panelLayout(ImVec2 display, float scale)
{
    const float gap = std::floor(5.0f * scale);
    const float top = ImGui::GetFrameHeight() + gap;
    const float height = std::max(display.y - top - gap, 1.0f);
    const float left =
        std::min(std::clamp(display.x * 0.19f, 190 * scale, 300 * scale), display.x * 0.23f);
    const float right =
        std::min(std::clamp(display.x * 0.24f, 240 * scale, 360 * scale), display.x * 0.32f);
    const float bottom = std::clamp(height * 0.23f, 108 * scale, 230 * scale);
    const float viewWidth = std::max(display.x - left - right - 4 * gap, 1.0f);
    const float viewHeight = std::max(height - bottom - gap, 1.0f);
    // On narrow windows, extend Assets under the left column to fit the actions and search.
    const bool narrow = viewWidth < 28 * ImGui::GetFontSize();
    const float leftHeight = narrow ? viewHeight : height;
    const float performance = std::min(leftHeight * 0.53f, 320 * scale);
    const float assetX = narrow ? gap : left + 2 * gap;
    const float detailsX = display.x - right - gap;
    return {
        {{gap, top}, {left, std::max(leftHeight - performance - gap, 1.0f)}},
        {{gap, top + leftHeight - performance}, {left, performance}},
        {{left + 2 * gap, top}, {viewWidth, viewHeight}},
        {{assetX, top + viewHeight + gap}, {std::max(detailsX - assetX - gap, 1.0f), bottom}},
        {{detailsX, top}, {right, height}},
    };
}

bool beginPanel(const char* title, const PanelRect& rect, ImGuiWindowFlags flags = 0)
{
    ImGui::SetNextWindowPos(rect.origin);
    ImGui::SetNextWindowSize(rect.size);
    return ImGui::Begin(title, nullptr,
                        flags | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                            ImGuiWindowFlags_NoBringToFrontOnFocus);
}
} // namespace

Editor::Editor(GLFWwindow* window, Engine& engine)
    : window_(window), engine_(engine), renderer_(engine.renderer()), assets_(engine.assets()),
      assetLoader_(engine.assetLoader()), scene_(engine.scene()), input_(window)
{
    glfwSetWindowSizeLimits(window_, 680, 420, GLFW_DONT_CARE, GLFW_DONT_CARE);
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    try
    {
        ImGui::GetIO().IniFilename = nullptr;
        loadFonts();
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
    // Keep the minimum window usable on high-DPI monitors.
    const auto display = ImGui::GetIO().DisplaySize;
    const float fit = std::min(display.x / 840.0f, display.y / 480.0f);
    // Use discrete font sizes while resizing.
    scale = std::clamp(scale, 1.0f, std::max(1.0f, std::floor(fit * 8) / 8));
    if (scale == appliedScale_)
        return scale;

    ImGuiStyle style;
    ImGui::StyleColorsDark(&style);
    style.FontSizeBase = fontSize;
    style.FontScaleDpi = scale;
    style.WindowPadding = {8.0f, 6.0f};
    style.FramePadding = {6.0f, 4.0f};
    style.ItemSpacing = {6.0f, 5.0f};
    style.WindowRounding = 3.0f;
    style.FrameRounding = 3.0f;
    style.Colors[ImGuiCol_WindowBg] = {0.019f, 0.022f, 0.029f, 1.0f};
    style.Colors[ImGuiCol_TitleBg] = {0.030f, 0.036f, 0.048f, 1.0f};
    style.Colors[ImGuiCol_TitleBgActive] = style.Colors[ImGuiCol_TitleBg];
    style.Colors[ImGuiCol_MenuBarBg] = style.Colors[ImGuiCol_TitleBg];
    style.Colors[ImGuiCol_PopupBg] = style.Colors[ImGuiCol_TitleBg];
    style.Colors[ImGuiCol_Border] = {0.055f, 0.065f, 0.085f, 1.0f};
    style.Colors[ImGuiCol_FrameBg] = {0.034f, 0.044f, 0.060f, 1.0f};
    style.Colors[ImGuiCol_Button] = {0.052f, 0.073f, 0.105f, 1.0f};
    style.Colors[ImGuiCol_Header] = {0.037f, 0.105f, 0.207f, 1.0f};
    style.Colors[ImGuiCol_TabSelected] = style.Colors[ImGuiCol_Header];
    style.Colors[ImGuiCol_Tab] = style.Colors[ImGuiCol_TitleBg];
    style.Colors[ImGuiCol_TabDimmed] = style.Colors[ImGuiCol_Tab];
    style.Colors[ImGuiCol_TabDimmedSelected] = style.Colors[ImGuiCol_TabSelected];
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

void Editor::createPlayer()
{
    const auto view = activeView();
    const auto forward = -glm::vec3(glm::inverse(view.view)[2]);
    const Ray ray{view.position, forward};
    const float hit = SceneQuery::raycastBounds(scene_, ray, view.settings.nearPlane);
    createEntity("Player",
                 [&](Entity player)
                 {
                     Transform pose;
                     pose.position = std::isfinite(hit) ? ray.at(hit) + glm::vec3(0, 0.01f, 0)
                                                        : view.position - glm::vec3(0, 1.65f, 0);
                     pose.rotation.y = glm::degrees(std::atan2(-forward.x, -forward.z));
                     scene_.transforms().setLocal(player, pose);

                     auto& capsule = scene_.add<ColliderComponent>(player);
                     capsule.shape = ColliderComponent::Shape::Capsule;
                     capsule.height = 1.8f;
                     capsule.radius = 0.35f;
                     capsule.center.y = capsule.height * 0.5f;
                     scene_.add<RigidBodyComponent>(player).type =
                         RigidBodyComponent::Type::Kinematic;
                     scene_.add<CharacterControllerComponent>(player);

                     const auto camera = scene_.create("Player Camera");
                     try
                     {
                         auto& settings = scene_.add<CameraComponent>(camera).settings;
                         settings.verticalFovDegrees = 72.0f;
                         Transform eye;
                         eye.position.y = 1.65f;
                         scene_.transforms().setParent(camera, player);
                         scene_.transforms().setLocal(camera, eye);
                         if (!scene_.mainCamera())
                             scene_.setMainCamera(camera);
                     }
                     catch (...)
                     {
                         scene_.destroy(camera);
                         throw;
                     }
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
        return true;
    }
    catch (const std::exception& error)
    {
        notifications_.show(NotificationType::Error, "Create object failed", error.what());
        return false;
    }
}

void Editor::updateColliderNotification()
{
    if (buildingColliders_ && !colliderNotice_)
        colliderNotice_ = notifications_.progress("Building mesh colliders");
    else if (!buildingColliders_ && colliderNotice_)
    {
        notifications_.dismiss(colliderNotice_);
        colliderNotice_ = 0;
    }
}

bool Editor::frame(float deltaTime)
{
    syncOverlay();
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    const float uiScale = updateStyle();
    const auto input = input_.sample();
    auto& io = ImGui::GetIO();
    if (input_.captured())
        io.ConfigFlags |= ImGuiConfigFlags_NoMouse;
    else
        io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
    ImGui::NewFrame();
    notifications_.tick(deltaTime);
    pollImport();
    if (selected_ && !scene_.entities().isAlive(selected_))
        selected_ = {};
    if (previewCamera_ && !scene_.tryGet<CameraComponent>(previewCamera_))
        previewCamera({});
    const bool wasPlaying = engine_.playSession() != nullptr;
    buildingColliders_ = !wasPlaying && !engine_.preparePhysics();
    updateColliderNotification();
    if (!drawMenuBar())
    {
        ImGui::EndFrame();
        return false;
    }
    const bool wasDirty = dirty_;
    const bool opening = !openingScene_.empty();
    const auto layout = panelLayout(io.DisplaySize, uiScale);
    const auto& [viewStart, viewSize] = layout.viewport;
    const ImVec2 viewEnd(viewStart.x + viewSize.x, viewStart.y + viewSize.y);
    const auto scale = io.DisplayFramebufferScale;
    const VkRect2D viewport{{int32_t(viewStart.x * scale.x), int32_t(viewStart.y * scale.y)},
                            {uint32_t(std::max(viewSize.x * scale.x, 1.0f)),
                             uint32_t(std::max(viewSize.y * scale.y, 1.0f))}};
    const float aspect = float(viewport.extent.width) / float(viewport.extent.height);
    const bool hovered =
        !opening && ImGui::IsMouseHoveringRect(viewStart, viewEnd, false) && !io.WantCaptureMouse;
    auto* play = engine_.playSession();
    // Show the exact loaded or restored pose before advancing the new scene.
    if (!sceneJustLoaded_ && wasPlaying == (play != nullptr))
    {
        try
        {
            std::optional<glm::vec2> cursorUV;
            if (hovered)
                cursorUV = (input.mousePosition() - glm::vec2(viewStart.x, viewStart.y)) /
                           glm::vec2(viewSize.x, viewSize.y);
            const bool gameInput = play && routePlayInput(*play, input, cursorUV, aspect);
            engine_.update(deltaTime, gameInput ? &input : nullptr,
                           [this](PhysicsSystem& physics)
                           {
                               physicsDebug_.applyPending(
                                   physics,
                                   CharacterSystem::controlledCharacter(engine_.activeScene()));
                           });
        }
        catch (const std::exception& error)
        {
            if (!play)
                throw;
            notifications_.show(NotificationType::Error, "Play Mode stopped", error.what());
            engine_.stopPlay();
            play = nullptr;
        }
    }
    sceneJustLoaded_ = false;
    if (play && !play->scene().mainCamera())
    {
        notifications_.show(NotificationType::Warning, "Play Mode stopped", "No active camera.");
        engine_.stopPlay();
        play = nullptr;
    }
    const bool switching = wasPlaying != (play != nullptr);
    if (switching)
    {
        physicsDebug_.reset();
        stopNavigation();
        input_.reset();
    }
    if (focusScene_)
    {
        camera_.frameScene(scene_, aspect);
        focusScene_ = false;
    }
    const float tanHalfFov = glm::tan(glm::radians(camera_.settings.verticalFovDegrees * 0.5f));
    const bool wasNavigating = navigating();
    if (!play && !switching)
        updateNavigation(input, deltaTime, viewSize.y, hovered);
    const bool gizmoInput = !play && !switching && !previewCamera_ && hovered && !wasNavigating &&
                            !navigating() && !io.AppFocusLost;
    const auto previousSelection = selected_;
    std::optional<VkOffset2D> pickPixel;
    if (!play && !switching)
        pickPixel = updatePicking(gizmoInput, viewport);

    ImGui::BeginDisabled(opening || play);
    if (beginPanel("Scene", layout.scene, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_MenuBar))
        drawScenePanel(aspect);
    ImGui::End();
    ImGui::EndDisabled();
    if (beginPanel("Performance", layout.performance))
        drawPerformancePanel();
    ImGui::End();
    ImGui::BeginDisabled(opening || play);
    if (beginPanel("Assets", layout.assets))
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
            const char* hint =
                assets_.models().empty() ? "Import a model in Assets" : "Add a model from Assets";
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
        if (!previewCamera_)
        {
            gizmo_.updateTool(gizmoInput, canScaleSelection());
            drawViewportTools(view);
        }
        if (selected_ && !previewCamera_)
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
    }
    bool editingLightAngle = false;
    ImGui::BeginDisabled(opening);
    if (beginPanel(play ? "Details" : "##Inspector", layout.details,
                   play ? 0 : ImGuiWindowFlags_NoTitleBar))
    {
        if (play)
            drawPlayDetails(*play);
        else
            drawInspector(editingLightAngle);
    }
    ImGui::End();
    ImGui::EndDisabled();
    if (physicsDebug_.enabled)
        drawPhysicsDebug(play, view);
    if (!play && !previewCamera_)
    {
        if (!physicsDebug_.enabled)
            drawColliderGizmo(view);
        const bool allowGizmo = gizmoInput && !gizmo_.dragging();
        const auto light = drawLightGizmos(view, allowGizmo, editingLightAngle);
        const auto camera = drawCameraGizmos(view, allowGizmo);
        if ((camera || light) && pickPixel)
        {
            // Consume the icon click before requesting a GPU readback.
            selected_ = camera ? camera : light;
            pickPixel.reset();
        }
    }
    if (dirty_ != wasDirty)
        updateTitle();
    NotificationView::draw(notifications_, uiScale);
    ImGui::Render();
    renderScene(viewport, pickPixel);
    return true;
}
