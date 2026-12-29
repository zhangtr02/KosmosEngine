#pragma once

#include "Core/Entity.h"
#include "Gizmos/TransformGizmo.h"
#include "Platform/GlfwInput.h"
#include "Renderer/RenderOptions.h"
#include "Runtime/Camera/FreeFlightController.h"
#include "Runtime/Camera/ViewportCamera.h"

struct PanelRect;
class Scene;
class SceneEditing;
class PlaySession;
class PhysicsDebug;

// UI coordinates drive interaction. Vulkan uses framebuffer pixels.
struct ViewportArea
{
    ViewportArea(const PanelRect& rect, const Input& input, bool opening, float uiScale);
    glm::vec2 origin, size;
    float uiScale;
    bool opening;
    Viewport pixels;
    float aspect;
    std::optional<glm::vec2> cursorUV;
};

class EditorViewport
{
  public:
    EditorViewport(SceneEditing& editing, GlfwInput& input);
    void reset(const EditorCameraState& state);
    void cancelInteraction();
    void validatePreview();
    CameraView activeView() const;
    EditorCameraState cameraState() const { return camera_.state(); }
    CameraSettings& cameraSettings() { return camera_.settings; }
    bool previewing() const { return bool(previewCamera_); }
    bool dragging() const { return gizmo_.dragging(); }
    bool navigating() const { return navigation_ != Navigation::Idle; }
    void focusEntity(Entity entity, float aspect);
    void update(const Input& input, float deltaTime, const ViewportArea& area, bool enabled,
                std::optional<uint32_t> pickResult);
    DebugView debugView() const;
    void drawTools(bool emptyAssets);
    void drawGizmos(const PlaySession* play, const PhysicsDebug& debug, bool editingAngle);
    std::optional<glm::ivec2> pickPixel() const { return pickPixel_; }

  private:
    enum class Navigation
    {
        Idle,
        Look,
        Pan
    };
    void previewCamera(Entity entity);
    void drawViewportTools(const ViewportProjection& view);
    void drawCameraPreview(const ViewportProjection& view);
    void updateNavigation(const Input& input, float deltaTime, float viewportHeight, bool hovered);
    void stopNavigation();
    float navigationDistance(glm::vec3 position) const;
    std::optional<glm::ivec2> updatePicking(bool gizmoInput, Viewport viewport,
                                            std::optional<uint32_t> id);
    SceneEditing& editing_;
    Scene& scene_;
    GlfwInput& input_;
    ViewportCamera camera_;
    Navigation navigation_ = Navigation::Idle;
    float speedStep_ = 0;
    FreeFlightController flight_;
    Entity previewCamera_;
    DebugView debugView_ = DebugView::Lit;
    TransformGizmo gizmo_;
    bool focusScene_ = false;
    bool awaitingPick_ = false;
    std::optional<glm::vec2> pickPress_;
    ViewportProjection view_{};
    bool opening_ = false;
    bool gizmoInput_ = false;
    Entity previousSelection_;
    std::optional<glm::ivec2> pickPixel_;
};
