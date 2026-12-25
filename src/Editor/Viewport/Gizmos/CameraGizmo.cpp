#include "Editor/UI/Icons.h"
#include "Editor/UI/Widgets.h"
#include "Editor/Viewport/ViewportProjection.h"
#include "Gizmos.h"
#include "Scene/Scene.h"
#include "Scene/Systems/CameraSystem.h"

#include <algorithm>
#include <cmath>
#include <imgui.h>

namespace
{
ImVec2 point(glm::vec2 v) { return {v.x, v.y}; }

void drawFrustum(ImDrawList& draw, const ViewportProjection& view, const CameraView& camera)
{
    const glm::vec3 eye(view.view * glm::vec4(camera.position, 1));
    if (-eye.z <= view.nearPlane)
        return;

    // Show a short section of the frustum at a legible screen size.
    const auto basis = glm::mat3(view.view) * glm::transpose(glm::mat3(camera.view));
    const float slope = std::tan(glm::radians(camera.settings.verticalFovDegrees * 0.5f));
    float depth = -eye.z * view.tanHalfFov * 200.0f * view.uiScale / view.size.y;
    if (camera.settings.farPlane > 0)
        depth = std::min(depth, camera.settings.farPlane);
    const auto center = eye - basis[2] * depth;
    const auto y = basis[1] * (depth * slope);
    const auto x = basis[0] * (depth * slope * view.aspect);
    const glm::vec3 corners[] = {center - x - y, center + x - y, center + x + y, center - x + y};
    const auto line = [&](glm::vec3 a, glm::vec3 b)
    {
        if (view.clipToNearPlane(a, b))
            draw.AddLine(point(view.projectCamera(a)), point(view.projectCamera(b)),
                         IM_COL32(255, 197, 72, 210), view.uiScale);
    };
    for (int i = 0; i < 4; ++i)
    {
        line(eye, corners[i]);
        line(corners[i], corners[(i + 1) % 4]);
    }
}
} // namespace

Entity drawCameraGizmos(const ViewportProjection& view, const Scene& scene, Entity selection,
                        bool cursorMode, bool acceptsInput)
{
    auto& draw = *ImGui::GetBackgroundDrawList();
    draw.PushClipRect(point(view.origin), point(view.origin + view.size), true);
    Entity hovered;
    for (const auto& [entity, camera] : scene.components<CameraComponent>())
    {
        const auto center = view.project(glm::vec3(scene.transforms().world(entity)[3]));
        if (!center)
            continue;
        const bool selected = entity == selection;
        if (selected)
        {
            drawFrustum(draw, view, CameraSystem::getView(scene, entity));
            if (!cursorMode)
                continue;
        }
        if (EditorWidgets::drawMarker(draw, point(*center), Icons::Camera, selected, acceptsInput))
            hovered = entity;
    }
    draw.PopClipRect();
    return hovered;
}
