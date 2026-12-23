#include "Editor/Editor.h"
#include "Scene/Systems/CameraSystem.h"

#include <algorithm>
#include <cmath>
#include <imgui.h>

namespace
{
ImVec2 point(glm::vec2 v) { return {v.x, v.y}; }

void drawFrustum(ImDrawList& draw, const EditorViewport& view, const CameraView& camera)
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

void drawIcon(ImDrawList& draw, glm::vec2 center, float scale, ImU32 color)
{
    const auto at = [&](float x, float y)
    {
        return point(center + glm::vec2(x, y) * scale);
    };
    draw.AddRectFilled(at(-10, -7), at(5, 7), IM_COL32(20, 24, 32, 235), 2 * scale);
    draw.AddRect(at(-9, -6), at(4, 6), color, 2 * scale, 2 * scale);
    draw.AddTriangleFilled(at(4, 0), at(10, -5), at(10, 5), color);
}
} // namespace

Entity Editor::drawCameraGizmos(const EditorViewport& view, bool acceptsInput) const
{
    auto& draw = *ImGui::GetBackgroundDrawList();
    draw.PushClipRect(point(view.origin), point(view.origin + view.size), true);
    const auto mouse = ImGui::GetMousePos();
    Entity hovered;
    for (const auto& [entity, camera] : scene_.components<CameraComponent>())
    {
        const auto center = view.project(glm::vec3(scene_.transforms().world(entity)[3]));
        if (!center)
            continue;
        const bool selected = entity == selected_;
        if (selected)
        {
            drawFrustum(draw, view, CameraSystem::getView(scene_, entity));
            if (!gizmo_.cursorMode())
                continue;
        }
        const bool hit = acceptsInput && glm::distance(*center, glm::vec2(mouse.x, mouse.y)) <=
                                             11.0f * view.uiScale;
        if (hit)
            hovered = entity;
        drawIcon(draw, *center, view.uiScale,
                 selected || hit ? IM_COL32(255, 197, 72, 255) : IM_COL32(165, 215, 255, 255));
    }
    draw.PopClipRect();
    if (hovered)
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    return hovered;
}
