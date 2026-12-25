#include "Editor/UI/Icons.h"
#include "Editor/UI/Widgets.h"
#include "Editor/Viewport/ViewportProjection.h"
#include "Gizmos.h"
#include "Scene/Scene.h"

#include <cmath>
#include <glm/gtc/constants.hpp>
#include <imgui.h>

namespace
{
constexpr ImU32 outerColor = IM_COL32(255, 207, 106, 128);
constexpr ImU32 innerColor = IM_COL32(255, 207, 106, 72);

ImVec2 point(glm::vec2 v) { return {v.x, v.y}; }

void drawRange(ImDrawList& draw, const ViewportProjection& view, const LightComponent& light,
               const glm::mat4& world, bool editingAngle)
{
    // Work in camera space so a cone crossing the near plane keeps its visible edges.
    const glm::vec3 origin(view.view * world[3]);
    const float scale = view.uiScale;
    const auto line = [&](glm::vec3 a, glm::vec3 b, ImU32 color)
    {
        if (!view.clipToNearPlane(a, b))
            return;
        draw.AddLine(point(view.projectCamera(a)), point(view.projectCamera(b)), color, scale);
    };
    const bool spot = light.type == LightComponent::Type::Spot;
    const auto ring = [&](glm::vec3 center, glm::vec3 u, glm::vec3 v, ImU32 color)
    {
        constexpr int segments = 64;
        auto previous = center + u;
        for (int i = 1; i <= segments; ++i)
        {
            const float angle = glm::two_pi<float>() * float(i) / segments;
            const auto next = center + u * std::cos(angle) + v * std::sin(angle);
            line(previous, next, color);
            previous = next;
        }
    };

    const glm::mat3 camera(view.view);
    if (!spot)
    {
        if (light.range > 0.0f && light.range < glm::length(origin))
            for (int i = 0; i < 3; ++i)
                ring(origin, camera[i] * light.range, camera[(i + 1) % 3] * light.range,
                     outerColor);
        return;
    }

    // Match the shader's normalized world direction. Scale never stretches the light radius.
    const auto axis = camera * -glm::vec3(world[2]);
    const float length = glm::length(axis);
    if (!(length > 0.0f))
        return;
    const auto direction = axis / length;
    // Draw the two sides across the view, independent of the camera's roll.
    auto side = glm::cross(direction, origin);
    if (glm::length(side) < 1e-5f)
        side = glm::cross(direction,
                          std::abs(direction.y) < 0.99f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0));
    const auto u = glm::normalize(side);
    const auto v = glm::cross(direction, u);
    const float preview =
        2.0f * std::abs(origin.z) * view.tanHalfFov * 130.0f * scale / view.size.y;
    const float range = light.range > 0.0f ? light.range : preview;
    const auto cone = [&](float degrees, ImU32 color)
    {
        // The distance cutoff is spherical, even for a 90-degree half angle.
        const float angle = glm::radians(degrees);
        const float radius = range * std::sin(angle);
        const auto center = origin + direction * (range * std::cos(angle));
        ring(center, radius * u, radius * v, color);
        line(origin, center - radius * u, color);
        line(origin, center + radius * u, color);
    };
    cone(light.outerAngle, outerColor);
    if (editingAngle && light.innerAngle > 0 && light.innerAngle < light.outerAngle)
        cone(light.innerAngle, innerColor);
}
} // namespace

Entity drawLightGizmos(const ViewportProjection& view, const Scene& scene, Entity selection,
                       bool cursorMode, bool acceptsInput, bool editingAngle)
{
    auto& draw = *ImGui::GetBackgroundDrawList();
    draw.PushClipRect(point(view.origin), point(view.origin + view.size), true);
    Entity hovered;
    for (const auto& [entity, light] : scene.components<LightComponent>())
    {
        const auto world = scene.transforms().world(entity);
        const bool selected = entity == selection;
        if (selected)
        {
            drawRange(draw, view, light, world, editingAngle);
            if (!cursorMode)
                continue; // The transform handle already marks the pivot.
        }
        const auto pivot = view.project(glm::vec3(world[3]));
        if (!pivot)
            continue;
        const auto icon =
            light.type == LightComponent::Type::Spot ? Icons::SpotLight : Icons::PointLight;
        if (EditorWidgets::drawMarker(draw, point(*pivot), icon, selected, acceptsInput))
            hovered = entity;
    }
    draw.PopClipRect();
    return hovered;
}
