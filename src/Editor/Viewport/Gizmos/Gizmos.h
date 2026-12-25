#pragma once

#include "Scene/Entity.h"

struct ViewportProjection;
class Scene;
class PlaySession;
class PhysicsDebug;

Entity drawLightGizmos(const ViewportProjection& view, const Scene& scene, Entity selection,
                       bool cursorMode, bool acceptsInput, bool editingAngle);
Entity drawCameraGizmos(const ViewportProjection& view, const Scene& scene, Entity selection,
                        bool cursorMode, bool acceptsInput);
void drawColliderGizmo(const ViewportProjection& view, const Scene& scene, Entity selection);
void drawPhysicsDebug(ViewportProjection view, const Scene& scene, const PlaySession* play,
                      const PhysicsDebug& debug, bool captured);
