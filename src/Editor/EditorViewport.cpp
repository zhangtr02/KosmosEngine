#include "Editor.h"
#include "Scene/Systems/CameraSystem.h"

#include <algorithm>
#include <cmath>
#include <glm/matrix.hpp>
#include <imgui.h>
#include <imgui_impl_vulkan.h>
#include <limits>

CameraView Editor::activeView() const
{
    return previewCamera_ ? CameraSystem::getView(scene_, previewCamera_) : camera_.cameraView();
}

void Editor::previewCamera(Entity entity)
{
    if (entity == previewCamera_)
        return;
    stopNavigation();
    previewCamera_ = entity;
    pickPress_.reset();
    gizmo_.endDrag();
}

void Editor::drawCameraPreview(const EditorViewport& view)
{
    const bool isCamera = scene_.tryGet<CameraComponent>(selected_) != nullptr;
    // While previewing, follow a new camera selection. Leaving cameras ends the preview.
    if (previewCamera_ && previewCamera_ != selected_)
        previewCamera(isCamera ? selected_ : Entity{});
    if (!isCamera)
        return;

    const float margin = 8.0f * view.uiScale;
    ImGui::SetNextWindowPos({view.origin.x + margin, view.origin.y + margin});
    ImGui::SetNextWindowSizeConstraints({0, 0},
                                        {std::max(view.size.x - margin * 2, 1.0f), view.size.y});
    ImGui::SetNextWindowBgAlpha(0.85f);
    constexpr auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                           ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize |
                           ImGuiWindowFlags_NoFocusOnAppearing;
    if (ImGui::Begin("##CameraPreview", nullptr, flags))
    {
        bool preview = bool(previewCamera_);
        ImGui::BeginDisabled(navigating() || gizmo_.dragging());
        if (ImGui::Checkbox("Preview", &preview))
            previewCamera(preview ? selected_ : Entity{});
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("Right-drag to look, WASD/QE to move. Esc exits preview.");
        if (previewCamera_)
        {
            ImGui::SameLine();
            ImGui::TextUnformatted(scene_.entities().name(previewCamera_).c_str());
        }
    }
    ImGui::End();
}

bool Editor::canScaleSelection() const
{
    return !scene_.tryGet<CameraComponent>(selected_) || scene_.tryGet<ModelComponent>(selected_) ||
           scene_.tryGet<LightComponent>(selected_) ||
           !scene_.transforms().children(selected_).empty();
}

void Editor::stopNavigation()
{
    navigation_ = Navigation::Idle;
    flight_.stop();
    input_.capture(false);
}

void Editor::updateNavigation(const Input& input, float deltaTime, float viewportHeight,
                              bool hovered)
{
    const auto& io = ImGui::GetIO();
    if (!input_.focused() || io.WantTextInput || (!hovered && !navigating()) || gizmo_.dragging() ||
        !openingScene_.empty() || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) ||
        (previewCamera_ && ImGui::IsKeyPressed(ImGuiKey_Escape, false)))
    {
        stopNavigation();
        return;
    }

    // A drag must start in the viewport, never by crossing it with a button held.
    const auto held = [&](MouseButton button)
    {
        return input.isDown(button) && (navigating() || input.isPressed(button));
    };
    const auto mode = held(MouseButton::Right)    ? Navigation::Look
                      : held(MouseButton::Middle) ? Navigation::Pan
                                                  : Navigation::Idle;
    if (!navigating() && mode == Navigation::Idle && input.scrollDelta().y == 0)
        return;
    const bool starting = mode != navigation_;
    if (starting)
    {
        if (mode == Navigation::Idle)
        {
            stopNavigation();
            return;
        }
        input_.capture(true);
        navigation_ = mode;
        flight_.stop();
    }

    const auto camera = activeView();
    const auto axes = glm::transpose(glm::mat3(camera.view));
    const float distance = navigationDistance(camera.position);
    const float cruise = std::min(0.5f * distance, 80.0f);
    const float wheel = input.scrollDelta().y;
    FlightMotion motion;
    if (mode == Navigation::Idle)
        motion.translation = -axes[2] * (wheel * cruise * 0.2f);
    else if (mode == Navigation::Pan)
    {
        if (starting)
            return;
        const auto delta = input.mouseDelta();
        const float scale =
            2 * glm::tan(glm::radians(camera.settings.verticalFovDegrees * 0.5f)) / viewportHeight;
        motion.translation = (-axes[0] * delta.x + axes[1] * delta.y) * (distance * scale);
    }
    else
    {
        auto controls = FlightInput::from(input);
        if (starting)
            controls.look = {};
        if (io.WantCaptureKeyboard || io.KeyCtrl)
        {
            controls.movement = {};
            flight_.stop();
        }
        // Keep the editor's distance-based cruise speed and logarithmic wheel adjustment.
        speedStep_ = std::clamp(speedStep_ + wheel, -40.0f, 40.0f);
        const float speed = cruise * std::pow(10.0f, speedStep_ / 40.0f);
        const float boosted = std::min(controls.boost ? speed * 10.0f : speed, 200.0f);
        motion = flight_.update(controls, camera, deltaTime, boosted, 0.1f);
    }
    if (!motion.turning() && motion.translation == glm::vec3(0))
        return;
    if (!previewCamera_)
    {
        camera_.move(motion);
        return;
    }
    if (motion.apply(scene_, previewCamera_, camera))
        dirty_ = true;
}

float Editor::navigationDistance(glm::vec3 position) const
{
    float distance = std::numeric_limits<float>::infinity();
    for (const auto& [entity, model] : scene_.components<ModelComponent>())
    {
        // Measure in the object's oriented frame, with scale baked into the bounds.
        const auto world = scene_.transforms().world(entity);
        const auto scale =
            glm::vec3(glm::length(world[0]), glm::length(world[1]), glm::length(world[2]));
        const auto bounds = model.bounds().scaled(scale);
        const auto eye = glm::vec3(glm::inverse(world) * glm::vec4(position, 1.0f)) * scale;
        // Keep moving inside the box, but cap the influence of very large scenes.
        distance = std::min(distance, bounds.distanceTo(eye) + std::min(bounds.radius(), 10.0f));
    }
    return std::isfinite(distance) ? std::max(distance, 0.0001f) : 2.0f;
}

void Editor::focusEntity(Entity entity, float aspect)
{
    previewCamera({});
    const auto& transforms = scene_.transforms();
    const auto world = transforms.world(entity);
    const auto* model = scene_.tryGet<ModelComponent>(entity);
    if (!model)
    {
        camera_.frameModel(glm::vec3(world[3]), 1.0f, aspect);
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
    camera_.frameModel(center, std::max(radius, 0.00001f), aspect);
    selected_ = entity;
}

std::optional<VkOffset2D> Editor::updatePicking(bool gizmoInput, VkRect2D viewport)
{
    const auto& io = ImGui::GetIO();
    const auto scale = io.DisplayFramebufferScale;
    if (const auto id = renderer_.takePickResult(); id && !previewCamera_)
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
        if (previewCamera_)
            previewCamera({});
        else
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

void Editor::renderScene(VkRect2D viewport, std::optional<VkOffset2D> pickPixel)
{
    const auto overlay = [&](VkCommandBuffer command)
    {
        const auto target = renderer_.overlayTarget();
        if (target.format == overlay_.format && target.imageCount == overlay_.imageCount)
        {
            auto queueLock = renderer_.lockQueues();
            ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), command);
        }
    };
    if (engine_.playSession())
        engine_.renderMainCamera(viewport, overlay);
    else
        engine_.render(activeView(), viewport, previewCamera_ ? Entity{} : selected_, overlay,
                       pickPixel);
}
