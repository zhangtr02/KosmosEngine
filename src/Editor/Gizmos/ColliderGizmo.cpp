#include "Editor/Editor.h"
#include "Physics/ColliderGeometry.h"

#include <cmath>
#include <glm/gtc/constants.hpp>
#include <imgui.h>

void Editor::drawColliderGizmo(const EditorViewport& view) const
{
    const auto* collider = scene_.tryGet<ColliderComponent>(selected_);
    if (!collider)
        return;
    const auto shape = worldCollider(*collider, scene_.transforms().world(selected_));
    if (!shape)
        return;

    auto* draw = ImGui::GetBackgroundDrawList();
    draw->PushClipRect({view.origin.x, view.origin.y},
                       {view.origin.x + view.size.x, view.origin.y + view.size.y}, true);
    const auto axes = glm::mat3(view.view) * glm::mat3_cast(shape->pose.rotation);
    const auto center = glm::vec3(view.view * glm::vec4(shape->pose.position, 1));
    const auto line = [&](glm::vec3 a, glm::vec3 b)
    {
        a = center + axes * a;
        b = center + axes * b;
        if (!view.clipToNearPlane(a, b))
            return;
        const auto p = view.projectCamera(a);
        const auto q = view.projectCamera(b);
        draw->AddLine({p.x, p.y}, {q.x, q.y}, IM_COL32(48, 235, 160, 220), view.uiScale);
    };

    using Shape = ColliderComponent::Shape;
    if (shape->shape == Shape::Box)
    {
        const auto half = shape->size * 0.5f;
        for (int axis = 0; axis < 3; ++axis)
            for (int i : {-1, 1})
                for (int j : {-1, 1})
                {
                    auto p = half;
                    p[(axis + 1) % 3] *= float(i);
                    p[(axis + 2) % 3] *= float(j);
                    auto q = p;
                    q[axis] *= -1.0f;
                    line(p, q);
                }
    }
    else
    {
        const glm::vec3 x(shape->radius, 0, 0), y(0, shape->radius, 0), z(0, 0, shape->radius);
        const auto arc = [&](glm::vec3 origin, glm::vec3 u, glm::vec3 v, int segments = 48)
        {
            auto previous = origin + u;
            for (int i = 1; i <= segments; ++i)
            {
                const float a = glm::two_pi<float>() * float(i) / 48.0f;
                const auto next = origin + u * std::cos(a) + v * std::sin(a);
                line(previous, next);
                previous = next;
            }
        };
        if (shape->shape == Shape::Sphere || shape->halfCylinder == 0)
        {
            arc({}, x, z);
            arc({}, x, y);
            arc({}, z, y);
        }
        else
        {
            const glm::vec3 h(0, shape->halfCylinder, 0);
            arc(h, x, z);
            arc(-h, x, z);
            for (auto axis : {x, z})
            {
                line(axis - h, axis + h);
                line(-axis - h, -axis + h);
                arc(h, axis, y, 24);
                arc(-h, axis, -y, 24);
            }
        }
    }
    draw->PopClipRect();
}
