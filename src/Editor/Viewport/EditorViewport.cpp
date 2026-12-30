#include "EditorViewport.h"
#include "Editor/SceneEditing.h"
#include "Editor/UI/EditorLayout.h"
#include "Gizmos/Gizmos.h"
#include "PhysicsDebug.h"
#include "Runtime/PlaySession.h"
#include "Scene/Systems/CameraSystem.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <glm/matrix.hpp>
#include <imgui.h>
#include <limits>

namespace
{
bool beginViewportOverlay(const ViewportProjection& view, const char* name, bool right)
{
    const float margin = 8.0f * view.uiScale;
    const float x = right ? view.origin.x + view.size.x - margin : view.origin.x + margin;
    ImGui::SetNextWindowPos({x, view.origin.y + margin}, ImGuiCond_Always,
                            {right ? 1.0f : 0.0f, 0});
    ImGui::SetNextWindowSizeConstraints({0, 0},
                                        {std::max(view.size.x - margin * 2, 1.0f), view.size.y});
    ImGui::SetNextWindowBgAlpha(0.9f);
    constexpr auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                           ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize |
                           ImGuiWindowFlags_NoFocusOnAppearing;
    return ImGui::Begin(name, nullptr, flags);
}

const char* unavailableReason(DebugView view, const SceneRenderSettings& settings)
{
    if (view == DebugView::SSAO && !settings.ssao)
        return "Enable SSAO in Rendering.";
    if ((view == DebugView::SSR || view == DebugView::SSRConfidence) && !settings.ssr)
        return "Enable SSR in Rendering.";
    if ((view == DebugView::ShadowCascades || view == DebugView::ShadowVisibility) &&
        !settings.shadows)
        return "Enable shadows in Rendering.";
    return nullptr;
}

void drawViewMenu(DebugView& current, const SceneRenderSettings& settings)
{
    using enum DebugView;
    static constexpr std::array labels{"Lit",
                                       "Base Color",
                                       "World Normal",
                                       "Geometric Normal",
                                       "Roughness",
                                       "Metallic",
                                       "Material AO",
                                       "Emissive",
                                       "UV",
                                       "Linear Depth",
                                       "Shadow Cascades",
                                       "Shadow Visibility",
                                       "Light Count",
                                       "SSAO",
                                       "SSR",
                                       "SSR Confidence",
                                       "Object ID",
                                       "Velocity"};
    static_assert(labels.size() == size_t(Velocity) + 1);
    if (!ImGui::BeginCombo("##ViewMode", labels[size_t(current)], ImGuiComboFlags_WidthFitPreview))
        return;
    const auto item = [&](DebugView view)
    {
        const char* reason = unavailableReason(view, settings);
        if (ImGui::MenuItem(labels[size_t(view)], nullptr, current == view, !reason))
            current = view;
        if (reason && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", reason);
    };
    item(Lit);
    ImGui::Separator();
    if (ImGui::BeginMenu("Material"))
    {
        for (auto view : {BaseColor, WorldNormal, GeometricNormal, Roughness, Metallic, MaterialAO,
                          Emissive, UV})
            item(view);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Lighting"))
    {
        for (auto view : {ShadowCascades, ShadowVisibility, LightCount})
            item(view);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Buffers"))
    {
        for (auto view : {LinearDepth, SSAO, SSR, SSRConfidence, ObjectID, Velocity})
            item(view);
        ImGui::EndMenu();
    }
    ImGui::EndCombo();
}
} // namespace

ViewportArea::ViewportArea(const PanelRect& rect, const Input& input, bool loading,
                           float scaleFactor)
    : uiScale(scaleFactor), opening(loading)
{
    const auto& io = ImGui::GetIO();
    const auto& [viewStart, viewSize] = rect;
    origin = {viewStart.x, viewStart.y};
    size = {viewSize.x, viewSize.y};
    const ImVec2 viewEnd(viewStart.x + viewSize.x, viewStart.y + viewSize.y);
    const auto scale = io.DisplayFramebufferScale;
    pixels = Viewport{{int32_t(viewStart.x * scale.x), int32_t(viewStart.y * scale.y)},
                      {uint32_t(std::max(viewSize.x * scale.x, 1.0f)),
                       uint32_t(std::max(viewSize.y * scale.y, 1.0f))}};
    aspect = float(pixels.size.x) / float(pixels.size.y);
    const bool hovered =
        !opening && ImGui::IsMouseHoveringRect(viewStart, viewEnd, false) && !io.WantCaptureMouse;

    if (hovered)
        cursorUV = (input.mousePosition() - origin) / size;
}

EditorViewport::EditorViewport(SceneEditing& editing, GlfwInput& input)
    : editing_(editing), scene_(editing.scene()), input_(input)
{
}

void EditorViewport::reset(const EditorCameraState& state)
{
    cancelInteraction();
    previewCamera_ = {};
    debugView_ = DebugView::Lit;
    camera_.restore(state);
    focusScene_ = !state.pose && !scene_.components<ModelComponent>().empty();
}

void EditorViewport::cancelInteraction()
{
    stopNavigation();
    gizmo_.endDrag();
    pickPress_.reset();
    pickPixel_.reset();
    awaitingPick_ = false;
}

void EditorViewport::validatePreview()
{
    if (previewCamera_ && !scene_.tryGet<CameraComponent>(previewCamera_))
        previewCamera({});
}

void EditorViewport::update(const Input& input, float deltaTime, const ViewportArea& area,
                            bool enabled, std::optional<uint32_t> pickResult)
{
    opening_ = area.opening;
    const auto& io = ImGui::GetIO();
    const float aspect = area.aspect;
    const auto viewSize = area.size;
    const bool hovered = area.cursorUV.has_value();
    if (focusScene_)
    {
        camera_.frameScene(scene_, aspect);
        focusScene_ = false;
    }
    const float tanHalfFov = glm::tan(glm::radians(camera_.settings.verticalFovDegrees * 0.5f));
    const bool wasNavigating = navigating();
    if (enabled)
        updateNavigation(input, deltaTime, viewSize.y, hovered);
    gizmoInput_ = enabled && !previewCamera_ && hovered && !wasNavigating && !navigating() &&
                  !io.AppFocusLost;
    previousSelection_ = editing_.selected();

    pickPixel_.reset();
    if (enabled)
        pickPixel_ = updatePicking(gizmoInput_, area.pixels, pickResult);
    view_ = {glm::mat4(1.0f), area.origin, viewSize, aspect, tanHalfFov, camera_.settings.nearPlane,
             area.uiScale};
}

void EditorViewport::drawTools(bool emptyAssets)
{
    const auto& io = ImGui::GetIO();
    const auto& view = view_;
    const auto viewStart = view.origin;
    const auto viewSize = view.size;
    const auto selected = editing_.selected();
    if (selected && gizmoInput_ && !gizmo_.dragging() && !io.WantCaptureKeyboard &&
        io.KeyMods == ImGuiMod_None && ImGui::IsKeyPressed(ImGuiKey_F, false))
        focusEntity(selected, view.aspect);

    view_.view = camera_.view();
    if (!previewCamera_ && scene_.components<ModelComponent>().empty() && !selected)
    {
        const char* hint = emptyAssets ? "Import a model in Assets" : "Add a model from Assets";
        const auto size = ImGui::CalcTextSize(hint);
        if (size.x < viewSize.x)
            ImGui::GetBackgroundDrawList()->AddText({viewStart.x + (viewSize.x - size.x) * 0.5f,
                                                     viewStart.y + (viewSize.y - size.y) * 0.5f},
                                                    ImGui::GetColorU32(ImGuiCol_TextDisabled),
                                                    hint);
    }
    if (selected != previousSelection_)
        gizmo_.endDrag();
    drawCameraPreview(view);
    if (!previewCamera_)
        gizmo_.updateTool(gizmoInput_, editing_.canScaleSelection());
    drawViewportTools(view);
    if (selected && !previewCamera_)
    {
        auto& transforms = scene_.transforms();
        // Work in parent space so edits write directly to the local transform.
        auto parentView = view;
        parentView.view *= transforms.world(transforms.parent(selected));
        auto local = transforms.local(selected);
        gizmo_.edit(parentView, gizmoInput_, local.position, local.rotation, local.scale);
        editing_.setTransform(selected, local);
    }
    if (gizmoInput_ && !gizmo_.dragging() && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        pickPress_ = glm::vec2(io.MousePos.x, io.MousePos.y);
}

void EditorViewport::drawGizmos(const PlaySession* play, const PhysicsDebug& debug,
                                bool editingAngle)
{
    if (debug.enabled)
    {
        const auto camera = play ? play->renderCamera() : activeView();
        auto projection = view_;
        projection.view = camera.view;
        projection.tanHalfFov = glm::tan(glm::radians(camera.settings.verticalFovDegrees * 0.5f));
        projection.nearPlane = camera.settings.nearPlane;
        drawPhysicsDebug(projection, play ? play->scene() : scene_, play, debug, input_.captured());
    }
    if (play || previewCamera_)
        return;
    const auto selected = editing_.selected();
    if (!debug.enabled)
        drawColliderGizmo(view_, scene_, selected);
    const bool allowGizmo = gizmoInput_ && !gizmo_.dragging();
    const auto light =
        drawLightGizmos(view_, scene_, selected, gizmo_.cursorMode(), allowGizmo, editingAngle);
    const auto camera = drawCameraGizmos(view_, scene_, selected, gizmo_.cursorMode(), allowGizmo);
    if ((camera || light) && pickPixel_)
    {
        // Consume the icon click before requesting a GPU readback.
        awaitingPick_ = false;
        editing_.select(camera ? camera : light);
        pickPixel_.reset();
    }
}

CameraView EditorViewport::activeView() const
{
    return previewCamera_ ? CameraSystem::getView(scene_, previewCamera_) : camera_.cameraView();
}

void EditorViewport::previewCamera(Entity entity)
{
    if (entity == previewCamera_)
        return;
    stopNavigation();
    previewCamera_ = entity;
    pickPress_.reset();
    gizmo_.endDrag();
}

void EditorViewport::drawCameraPreview(const ViewportProjection& view)
{
    const auto selected = editing_.selected();
    const bool isCamera = scene_.tryGet<CameraComponent>(selected) != nullptr;
    // While previewing, follow a new camera selection. Leaving cameras ends the preview.
    if (previewCamera_ && previewCamera_ != selected)
        previewCamera(isCamera ? selected : Entity{});
    if (!isCamera)
        return;

    if (beginViewportOverlay(view, "##CameraPreview", true))
    {
        bool preview = bool(previewCamera_);
        ImGui::BeginDisabled(navigating() || gizmo_.dragging());
        if (ImGui::Checkbox("Preview", &preview))
            previewCamera(preview ? selected : Entity{});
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

DebugView EditorViewport::debugView() const
{
    return unavailableReason(debugView_, scene_.rendering) ? DebugView::Lit : debugView_;
}

void EditorViewport::drawViewportTools(const ViewportProjection& view)
{
    const float padding = 3.0f * view.uiScale;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {padding, padding});
    const bool visible = beginViewportOverlay(view, "##TransformTools", false);
    ImGui::PopStyleVar();
    if (visible)
    {
        ImGui::BeginDisabled(opening_ || navigating() || gizmo_.dragging());
        if (!previewCamera_)
        {
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {view.uiScale, 0});
            gizmo_.drawToolbar(editing_.canScaleSelection());
            ImGui::PopStyleVar();
            ImGui::SameLine(0, padding * 2);
        }
        debugView_ = debugView();
        drawViewMenu(debugView_, scene_.rendering);
        ImGui::EndDisabled();
    }
    ImGui::End();
}

void EditorViewport::stopNavigation()
{
    navigation_ = Navigation::Idle;
    flight_.stop();
    input_.capture(false);
}

void EditorViewport::updateNavigation(const Input& input, float deltaTime, float viewportHeight,
                                      bool hovered)
{
    const auto& io = ImGui::GetIO();
    if (!input_.focused() || io.WantTextInput || (!hovered && !navigating()) || gizmo_.dragging() ||
        opening_ || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) ||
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
        editing_.markModified();
}

float EditorViewport::navigationDistance(glm::vec3 position) const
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

void EditorViewport::focusEntity(Entity entity, float aspect)
{
    previewCamera({});
    const auto& transforms = scene_.transforms();
    const auto world = transforms.world(entity);
    const auto* model = scene_.tryGet<ModelComponent>(entity);
    if (!model)
    {
        camera_.frameModel(glm::vec3(world[3]), 1.0f, aspect);
        editing_.select(entity);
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
    editing_.select(entity);
}

std::optional<glm::ivec2> EditorViewport::updatePicking(bool gizmoInput, Viewport viewport,
                                                        std::optional<uint32_t> id)
{
    const auto& io = ImGui::GetIO();
    const auto scale = io.DisplayFramebufferScale;
    // A delayed readback must not override a newer selection or Escape.
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || previewCamera_)
        awaitingPick_ = false;
    if (id && awaitingPick_)
    {
        awaitingPick_ = false;
        const Entity hit{*id};
        editing_.select(scene_.entities().isAlive(hit) ? hit : Entity{});
    }
    std::optional<glm::ivec2> pickPixel;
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
            editing_.select({});
        pickPress_.reset();
        awaitingPick_ = false;
    }
    if (pickPress_)
    {
        const bool click = gizmoInput && !gizmo_.dragging() &&
                           glm::distance(mouse, *pickPress_) <= io.MouseDragThreshold;
        if (click && ImGui::IsMouseReleased(leftButton))
            pickPixel = glm::ivec2{int32_t(mouse.x * scale.x) - viewport.origin.x,
                                   int32_t(mouse.y * scale.y) - viewport.origin.y};
        if (!click || !ImGui::IsMouseDown(leftButton))
            pickPress_.reset();
    }
    if (pickPixel)
        awaitingPick_ = true;
    return pickPixel;
}
