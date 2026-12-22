#include "Editor.h"

#include <cmath>
#include <glm/gtc/constants.hpp>
#include <imgui.h>

namespace
{
constexpr ImU32 selectedColor = IM_COL32(255, 197, 72, 255);
constexpr ImU32 outerColor = IM_COL32(255, 207, 106, 128);
constexpr ImU32 innerColor = IM_COL32(255, 207, 106, 72);
constexpr ImU32 outline = IM_COL32(20, 24, 32, 235);

ImVec2 point(glm::vec2 v) { return {v.x, v.y}; }

void drawRange(ImDrawList& draw, const EditorViewport& view, const LightComponent& light,
               const glm::mat4& world, bool editingAngle)
{
    // Work in camera space so a cone crossing the near plane keeps its visible edges.
    const glm::vec3 origin(view.view * world[3]);
    const float scale = view.uiScale;
    const auto line = [&](glm::vec3 a, glm::vec3 b, ImU32 color)
    {
        const float nearZ = -view.nearPlane;
        if (a.z > nearZ && b.z > nearZ)
            return;
        if (a.z > nearZ)
            a = glm::mix(a, b, (nearZ - a.z) / (b.z - a.z));
        else if (b.z > nearZ)
            b = glm::mix(b, a, (nearZ - b.z) / (a.z - b.z));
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

void drawIcon(ImDrawList& draw, glm::vec2 center, float scale, bool spot, bool selected,
              bool hovered)
{
    const auto color = hovered    ? IM_COL32_WHITE
                       : selected ? selectedColor
                                  : IM_COL32(236, 239, 245, 255);
    draw.AddCircleFilled(point(center), 11.0f * scale, outline);
    if (hovered || selected)
        draw.AddCircle(point(center), 11.0f * scale, color, 0, 1.5f * scale);
    if (spot)
    {
        const auto top = center - glm::vec2(0, 5) * scale;
        draw.AddCircleFilled(point(top), 2.5f * scale, color);
        draw.AddTriangleFilled(point(top), point(center + glm::vec2(-6, 5) * scale),
                               point(center + glm::vec2(6, 5) * scale), color);
    }
    else
    {
        draw.AddCircleFilled(point(center), 3.5f * scale, color);
        for (int i = 0; i < 8; ++i)
        {
            const float angle = glm::quarter_pi<float>() * float(i);
            const auto ray = glm::vec2(std::cos(angle), std::sin(angle)) * scale;
            draw.AddLine(point(center + ray * 5.0f), point(center + ray * 8.0f), color, scale);
        }
    }
}
} // namespace

Entity Editor::drawLightGizmos(const EditorViewport& view, bool acceptsInput,
                               bool editingAngle) const
{
    auto& draw = *ImGui::GetBackgroundDrawList();
    draw.PushClipRect(point(view.origin), point(view.origin + view.size), true);
    const auto mouse = ImGui::GetMousePos();
    Entity hovered;
    for (const auto& [entity, object] : scene_.objects())
    {
        if (!object.light)
            continue;
        const auto world = scene_.worldTransform(entity);
        const bool selected = entity == selected_;
        if (selected)
        {
            drawRange(draw, view, *object.light, world, editingAngle);
            if (!gizmo_.cursorMode())
                continue; // The transform handle already marks the pivot.
        }
        const auto pivot = view.project(glm::vec3(world[3]));
        if (!pivot)
            continue;
        const auto center = *pivot;
        const bool hit = acceptsInput &&
                         glm::distance(center, glm::vec2(mouse.x, mouse.y)) <= 11.0f * view.uiScale;
        if (hit)
            hovered = entity;
        drawIcon(draw, center, view.uiScale, object.light->type == LightComponent::Type::Spot,
                 selected, hit);
    }
    draw.PopClipRect();
    if (hovered)
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    return hovered;
}
