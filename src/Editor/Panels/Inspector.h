#pragma once

#include "Core/Rendering/CameraSettings.h"
#include "Editor/SceneEditing.h"
#include <optional>

class PhysicsShapeCache;
class Renderer;

class Inspector
{
  public:
    Inspector(SceneEditing& editing, Renderer& renderer, const PhysicsShapeCache& shapes)
        : editing_(editing), renderer_(renderer), shapes_(shapes)
    {
    }
    void reset()
    {
        inspected_ = {};
        pendingTemperature_.reset();
    }
    void draw(CameraSettings& camera, bool preview, bool& editingLightAngle);

  private:
    void drawDetails(bool& editingLightAngle);
    void drawPhysicsProperties(Scene& scene, Entity entity);
    void drawModelProperties(ModelComponent& model);
    void drawAnimationControls(Animator& animator);
    static bool drawCameraSettings(CameraSettings& settings, bool showPlanes);
    void drawRenderingSettings(CameraSettings& camera, bool preview);
    SceneEditing& editing_;
    Renderer& renderer_;
    const PhysicsShapeCache& shapes_;
    Entity inspected_;
    std::optional<int> pendingTemperature_;
};
