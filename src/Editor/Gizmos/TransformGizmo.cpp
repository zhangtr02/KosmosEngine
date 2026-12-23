#include "TransformGizmo.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#include <imgui.h>

namespace
{
constexpr int centerHandle = 3;
constexpr int ringSegments = 64;
constexpr float ringStep = glm::two_pi<float>() / ringSegments;
constexpr std::array<ImU32, 4> colors{IM_COL32(244, 83, 82, 255), IM_COL32(105, 214, 116, 255),
                                      IM_COL32(92, 160, 255, 255), IM_COL32(221, 226, 235, 255)};
constexpr ImU32 highlight = IM_COL32(255, 220, 105, 255);

ImVec2 point(glm::vec2 value) { return {value.x, value.y}; }

std::optional<float> onAxis(const Ray& ray, glm::vec3 pivot, glm::vec3 axis)
{
    const float alignment = glm::dot(ray.direction, axis);
    const float denominator = 1.0f - alignment * alignment;
    if (denominator < 0.0025f)
        return {};
    const auto offset = ray.origin - pivot;
    return (glm::dot(axis, offset) - alignment * glm::dot(ray.direction, offset)) / denominator;
}

std::optional<glm::vec3> onRing(const Ray& ray, glm::vec3 pivot, glm::vec3 axis)
{
    // Work relative to the pivot to retain precision far from the world origin.
    const Ray local{ray.origin - pivot, ray.direction};
    const auto distance = local.intersect(Plane(axis, 0.0f), 0.0025f);
    if (!distance || *distance <= 0.0f)
        return {};
    const auto radial = local.at(*distance);
    if (glm::length(radial) <= *distance * 0.00001f)
        return {};
    return glm::normalize(radial);
}
} // namespace

void TransformGizmo::updateDrag(const EditorViewport& view, glm::vec2 mouse, glm::vec3& position,
                                glm::vec3& rotation, glm::vec3& scale)
{
    const auto& drag = *drag_;
    if (mouse == drag.mouse)
    {
        position = drag.position;
        rotation = drag.rotation;
        scale = drag.scale;
        return;
    }
    const auto mouseDelta = mouse - drag.mouse;
    const float screenDelta = glm::dot(mouseDelta, drag.screenDirection);
    if (mode_ == Mode::Translate)
    {
        if (drag.axis == centerHandle)
        {
            const float depth = -(view.view * glm::vec4(drag.position, 1.0f)).z;
            const auto offset = 2.0f * depth * view.tanHalfFov * mouseDelta / view.size;
            const glm::vec3 cameraDelta(offset.x * view.aspect, -offset.y, 0.0f);
            position = drag.position + glm::inverse(glm::mat3(view.view)) * cameraDelta;
            return;
        }
        float distance = screenDelta * drag.worldLength / drag.pixels;
        if (drag.axisStart)
        {
            const auto current = onAxis(view.ray(mouse), drag.position, drag.worldAxis);
            if (!current)
                return;
            distance = *current - *drag.axisStart;
        }
        position = drag.position + drag.worldAxis * distance;
    }
    else if (mode_ == Mode::Rotate)
    {
        float angle = screenDelta / drag.pixels;
        if (drag.radialStart)
        {
            const auto current = onRing(view.ray(mouse), drag.position, drag.worldAxis);
            if (!current)
                return;
            angle = std::atan2(glm::dot(drag.worldAxis, glm::cross(*drag.radialStart, *current)),
                               glm::dot(*drag.radialStart, *current));
        }
        const auto initial = glm::quat(glm::radians(drag.rotation));
        const auto rotated = glm::angleAxis(angle, drag.worldAxis) * initial;
        rotation = glm::degrees(glm::eulerAngles(glm::normalize(rotated)));
    }
    else
    {
        constexpr float minScale = 0.001f, maxScale = 1000.0f;
        const float factor = std::exp2(std::clamp(screenDelta / drag.pixels, -20.0f, 20.0f));
        if (drag.axis == centerHandle)
        {
            const float low = std::min({drag.scale.x, drag.scale.y, drag.scale.z});
            const float high = std::max({drag.scale.x, drag.scale.y, drag.scale.z});
            scale = drag.scale * std::clamp(factor, minScale / low, maxScale / high);
        }
        else
            scale[drag.axis] = std::clamp(drag.scale[drag.axis] * factor, minScale, maxScale);
    }
}

void TransformGizmo::updateTool(bool acceptsInput, bool allowScale)
{
    if (!allowScale && mode_ == Mode::Scale)
        mode_ = Mode::Translate;
    const auto& io = ImGui::GetIO();
    if (!acceptsInput || drag_ || io.WantCaptureKeyboard || io.KeyCtrl || io.KeyAlt ||
        io.KeySuper || io.KeyShift)
        return;

    if (ImGui::IsKeyPressed(ImGuiKey_Q, false))
        mode_ = Mode::Cursor;
    else if (ImGui::IsKeyPressed(ImGuiKey_W, false))
        mode_ = Mode::Translate;
    else if (ImGui::IsKeyPressed(ImGuiKey_E, false))
        mode_ = Mode::Rotate;
    else if (allowScale && ImGui::IsKeyPressed(ImGuiKey_R, false))
        mode_ = Mode::Scale;
}

void TransformGizmo::drawToolbar(bool allowScale)
{
    const float size = ImGui::GetFrameHeight() * 1.12f;
    const float radius = size * 0.29f;
    const float stroke = std::max(1.0f, radius * 0.18f);
    auto* draw = ImGui::GetWindowDrawList();
    const auto tool = [&](Mode mode, const char* label, const char* shortcut)
    {
        ImGui::PushID(label);
        ImGui::PushStyleColor(ImGuiCol_Button, mode == mode_
                                                   ? ImGui::GetStyleColorVec4(ImGuiCol_Header)
                                                   : ImVec4(0, 0, 0, 0));
        if (ImGui::Button("##Tool", {size, size}))
            mode_ = mode;
        ImGui::PopStyleColor();
        ImGui::PopID();
        ImGui::SetItemTooltip("%s (%s)", label, shortcut);

        const auto min = ImGui::GetItemRectMin();
        const auto at = [&](float x, float y)
        {
            return ImVec2(min.x + size * 0.5f + radius * x, min.y + size * 0.5f + radius * y);
        };
        const auto color = ImGui::GetColorU32(ImGuiCol_Text);
        switch (mode)
        {
        case Mode::Cursor:
            draw->AddTriangleFilled(at(-0.7f, -1), at(-0.52f, 0.72f), at(0, 0.08f), color);
            draw->AddTriangleFilled(at(-0.7f, -1), at(0, 0.08f), at(0.8f, 0), color);
            draw->AddLine(at(-0.15f, -0.1f), at(0.47f, 0.91f), color, stroke * 1.5f);
            break;
        case Mode::Translate:
            draw->AddLine(at(-0.8f, 0), at(0.8f, 0), color, stroke);
            draw->AddLine(at(0, -0.8f), at(0, 0.8f), color, stroke);
            for (float sign : {-1.0f, 1.0f})
            {
                const float base = sign * 0.55f;
                draw->AddTriangleFilled(at(sign, 0), at(base, -0.33f), at(base, 0.33f), color);
                draw->AddTriangleFilled(at(0, sign), at(-0.33f, base), at(0.33f, base), color);
            }
            break;
        case Mode::Rotate:
            draw->PathArcTo(at(0, 0), radius * 0.78f, -1.6f, 3.72f, 24);
            draw->PathStroke(color, ImDrawFlags_None, stroke);
            draw->AddTriangleFilled(at(-0.37f, -0.83f), at(-1.02f, -0.53f), at(-0.4f, -0.16f),
                                    color);
            break;
        case Mode::Scale:
            draw->AddLine(at(-0.6f, 0.6f), at(0.6f, -0.6f), color, stroke);
            draw->AddRectFilled(at(-0.94f, 0.36f), at(-0.36f, 0.94f), color);
            draw->AddRectFilled(at(0.16f, -0.94f), at(0.94f, -0.16f), color);
            break;
        }
    };
    tool(Mode::Cursor, "Select", "Q");
    ImGui::SameLine();
    tool(Mode::Translate, "Move", "W");
    ImGui::SameLine();
    tool(Mode::Rotate, "Rotate", "E");
    ImGui::SameLine();
    ImGui::BeginDisabled(!allowScale);
    tool(Mode::Scale, "Scale", "R");
    ImGui::EndDisabled();
}

void TransformGizmo::edit(const EditorViewport& view, bool acceptsInput, glm::vec3& position,
                          glm::vec3& rotation, glm::vec3& scale)
{
    const auto& io = ImGui::GetIO();
    const glm::vec2 mouse(io.MousePos.x, io.MousePos.y);
    bool cancelled = false;
    if (drag_)
    {
        if (io.AppFocusLost || !ImGui::IsMousePosValid(&io.MousePos) ||
            ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        {
            position = drag_->position;
            rotation = drag_->rotation;
            scale = drag_->scale;
            endDrag();
            cancelled = true;
        }
        else
        {
            if (ImGui::IsMouseDown(ImGuiMouseButton_Left) ||
                ImGui::IsMouseReleased(ImGuiMouseButton_Left))
                updateDrag(view, mouse, position, rotation, scale);
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
                endDrag();
        }
    }
    auto* draw = ImGui::GetBackgroundDrawList();
    draw->PushClipRect(point(view.origin), point(view.origin + view.size), true);
    const auto center = mode_ == Mode::Cursor ? std::nullopt : view.project(position);
    if (!center)
    {
        draw->PopClipRect();
        return;
    }
    const float depth = -(view.view * glm::vec4(position, 1.0f)).z;
    const float pixels = 72.0f * view.uiScale;
    const float length = 2.0f * depth * view.tanHalfFov * pixels / view.size.y;
    // The view includes the parent's transform. Keep handles a constant size under scale.
    const auto handleLength = [&](glm::vec3 direction)
    {
        return length / glm::length(glm::mat3(view.view) * direction);
    };
    const auto axes =
        mode_ == Mode::Scale ? glm::mat3_cast(glm::quat(glm::radians(rotation))) : glm::mat3(1.0f);
    const bool rings = mode_ == Mode::Rotate;
    const bool translating = mode_ == Mode::Translate;
    const int segments = rings ? ringSegments : 1;
    std::array<std::array<std::optional<glm::vec2>, ringSegments + 1>, 3> lines{};
    for (int axis = 0; axis < 3; ++axis)
    {
        if (rings)
            for (int i = 0; i <= segments; ++i)
            {
                const float angle = float(i) * ringStep;
                const auto radial =
                    axes[(axis + 1) % 3] * std::cos(angle) + axes[(axis + 2) % 3] * std::sin(angle);
                lines[axis][i] = view.project(position + radial * handleLength(radial));
            }
        else if (const auto tip = view.project(position + axes[axis] * handleLength(axes[axis]));
                 tip && glm::length(*tip - *center) >= 12.0f * view.uiScale)
        {
            lines[axis][0] = center;
            lines[axis][1] = tip;
        }
    }

    int hovered = -1;
    glm::vec2 dragDirection(1.0f, 0.0f);
    float dragPixels = pixels;
    const float centerSize = 7.0f * view.uiScale;
    if (acceptsInput && !drag_ && !cancelled)
    {
        const auto fromCenter = glm::abs(mouse - *center);
        const bool overCenter = translating ? glm::length(fromCenter) <= centerSize
                                            : glm::max(fromCenter.x, fromCenter.y) <= centerSize;
        if (!rings && overCenter)
            hovered = centerHandle;
        else
        {
            float best = 8.0f * view.uiScale;
            for (int axis = 0; axis < 3; ++axis)
                for (int i = 0; i < segments; ++i)
                {
                    const auto& a = lines[axis][i];
                    const auto& b = lines[axis][i + 1];
                    if (!a || !b)
                        continue;
                    const auto delta = *b - *a;
                    const float size = glm::length(delta);
                    if (size < 0.01f)
                        continue;
                    const auto direction = delta / size;
                    const float along = glm::dot(mouse - *a, direction);
                    const float distance = glm::length(
                        mouse - *a -
                        direction * std::clamp(along, rings ? 0.0f : size * 0.16f, size));
                    if (distance >= best)
                        continue;
                    best = distance;
                    hovered = axis;
                    dragDirection = direction;
                    dragPixels = rings ? std::max(size / ringStep, 18.0f * view.uiScale) : size;
                }
        }
        if (hovered >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            const auto axis = hovered == centerHandle ? glm::vec3(0.0f) : axes[hovered];
            const float axisLength = hovered == centerHandle ? length : handleLength(axis);
            drag_ = Drag{hovered,  mouse,    dragDirection, dragPixels, axisLength, axis,
                         position, rotation, scale,         {},         {}};
            if (translating && hovered != centerHandle)
                drag_->axisStart = onAxis(view.ray(mouse), position, axis);
            if (rings)
            {
                const auto ray = view.ray(mouse);
                // Use screen-space tangent motion for rings viewed nearly edge-on.
                if (std::abs(glm::dot(glm::normalize(position - ray.origin), axis)) > 0.12f)
                    drag_->radialStart = onRing(ray, position, axis);
            }
        }
    }

    const int active = drag_ ? drag_->axis : hovered;
    for (int axis = 0; axis < 3; ++axis)
    {
        const auto color = active == axis ? highlight : colors[axis];
        const float lineWidth = (active == axis ? 3.5f : 2.5f) * view.uiScale;
        for (int i = 0; i < segments; ++i)
            if (lines[axis][i] && lines[axis][i + 1])
                draw->AddLine(point(*lines[axis][i]), point(*lines[axis][i + 1]), color, lineWidth);
        if (rings || !lines[axis][1])
            continue;
        const auto tip = *lines[axis][1];
        if (translating)
        {
            const auto direction = glm::normalize(tip - *center);
            const auto base = tip - direction * (11.0f * view.uiScale);
            const auto side = glm::vec2(-direction.y, direction.x) * (5.0f * view.uiScale);
            draw->AddTriangleFilled(point(tip), point(base + side), point(base - side), color);
        }
        else
        {
            const glm::vec2 half(5.0f * view.uiScale);
            draw->AddRectFilled(point(tip - half), point(tip + half), color);
        }
    }
    const auto centerColor = active == centerHandle ? highlight : colors[centerHandle];
    if (translating)
        draw->AddCircleFilled(point(*center), centerSize, centerColor);
    else if (mode_ == Mode::Scale)
    {
        const glm::vec2 half(centerSize);
        draw->AddRectFilled(point(*center - half), point(*center + half), centerColor);
    }
    draw->PopClipRect();
}
