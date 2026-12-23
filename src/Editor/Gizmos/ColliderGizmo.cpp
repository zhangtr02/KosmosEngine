#include "Editor/Editor.h"
#include "Physics/ColliderGeometry.h"

#include <algorithm>
#include <cmath>
#include <glm/gtc/constants.hpp>
#include <imgui.h>

namespace
{
constexpr ImU32 green = IM_COL32(48, 235, 160, 220);
constexpr ImU32 blue = IM_COL32(77, 165, 255, 220);
constexpr ImU32 orange = IM_COL32(255, 164, 57, 230);
constexpr ImU32 purple = IM_COL32(185, 101, 255, 245);
constexpr ImU32 yellow = IM_COL32(255, 227, 58, 255);
constexpr ImU32 red = IM_COL32(255, 74, 73, 255);
constexpr ImU32 cyan = IM_COL32(63, 249, 255, 255);

void drawLine(const EditorViewport& view, glm::vec3 a, glm::vec3 b, ImU32 color)
{
    a = glm::vec3(view.view * glm::vec4(a, 1));
    b = glm::vec3(view.view * glm::vec4(b, 1));
    if (!view.clipToNearPlane(a, b))
        return;
    const auto p = view.projectCamera(a);
    const auto q = view.projectCamera(b);
    ImGui::GetBackgroundDrawList()->AddLine({p.x, p.y}, {q.x, q.y}, color, view.uiScale);
}

void drawCollider(const EditorViewport& view, const Scene& scene, Entity entity,
                  const glm::mat4& world, const ColliderComponent& collider, ImU32 color)
{
    if (collider.shape == ColliderComponent::Shape::Mesh)
    {
        if (const auto* model = scene.tryGet<ModelComponent>(entity))
        {
            ColliderComponent box;
            box.center = model->asset().bounds.center();
            box.size = model->asset().bounds.extent() * 2.0f;
            drawCollider(view, scene, entity, world, box, color);
        }
        return;
    }
    const auto shape = worldCollider(collider, world);
    if (!shape)
        return;
    const auto axes = glm::mat3_cast(shape->pose.rotation);
    const auto center = shape->pose.position;
    const auto line = [&](glm::vec3 a, glm::vec3 b)
    {
        drawLine(view, center + axes * a, center + axes * b, color);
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
}

bool drawArrow(const EditorViewport& view, glm::vec3 start, glm::vec3 end, ImU32 color)
{
    auto* draw = ImGui::GetBackgroundDrawList();
    auto a = glm::vec3(view.view * glm::vec4(start, 1));
    auto b = glm::vec3(view.view * glm::vec4(end, 1));
    if (!view.clipToNearPlane(a, b))
        return false;
    const auto p = view.projectCamera(a);
    const auto q = view.projectCamera(b);
    const float length = glm::distance(p, q);
    if (length < 4 * view.uiScale)
        return false;
    draw->AddLine({p.x, p.y}, {q.x, q.y}, color, 2 * view.uiScale);
    const auto tip = (q - p) * std::min(0.5f, 7.0f * view.uiScale / length);
    const auto side = glm::vec2(-tip.y, tip.x) * 0.55f;
    const auto left = q - tip + side;
    const auto right = q - tip - side;
    draw->AddTriangleFilled({q.x, q.y}, {left.x, left.y}, {right.x, right.y}, color);
    return true;
}

void drawTrace(const EditorViewport& view, const PhysicsDebug::Trace& trace)
{
    auto* draw = ImGui::GetBackgroundDrawList();
    const auto end = trace.hit ? trace.hit->position : trace.ray.at(PhysicsDebug::range);
    drawArrow(view, trace.ray.origin, end, yellow);
    const bool pushed = trace.impulse != glm::vec3(0);
    if (trace.hit)
        drawArrow(view, end, end + trace.hit->normal * 0.6f, cyan);
    const bool pushArrow = pushed && drawArrow(view, end, end + glm::normalize(trace.impulse), red);

    // Looking down the ray collapses it to a point. An X denotes a push into the screen.
    if (const auto p = view.project(end))
    {
        const ImVec2 center(p->x, p->y);
        const float r = 4 * view.uiScale;
        draw->AddCircle(center, 2 * r, yellow, 24, 1.5f * view.uiScale);
        if (pushed && !pushArrow)
        {
            for (int sign : {-1, 1})
                draw->AddLine({p->x - r, p->y - sign * r}, {p->x + r, p->y + sign * r}, red,
                              2 * view.uiScale);
        }
        else if (trace.hit)
            draw->AddCircleFilled(center, 3 * view.uiScale, red);
    }
}
} // namespace

void Editor::drawColliderGizmo(const EditorViewport& view) const
{
    const auto* collider = scene_.tryGet<ColliderComponent>(selected_);
    if (!collider || !collider->enabled || collider->shape == ColliderComponent::Shape::Mesh)
        return;
    auto* draw = ImGui::GetBackgroundDrawList();
    draw->PushClipRect({view.origin.x, view.origin.y},
                       {view.origin.x + view.size.x, view.origin.y + view.size.y}, true);
    drawCollider(view, scene_, selected_, scene_.transforms().world(selected_), *collider,
                 collider->isTrigger ? purple : green);
    draw->PopClipRect();
}

void Editor::drawPhysicsDebug(const PlaySession* play, EditorViewport view) const
{
    const auto& scene = play ? play->scene() : scene_;
    if (scene.components<ColliderComponent>().empty())
        return;
    auto* draw = ImGui::GetBackgroundDrawList();
    if (play && input_.captured())
    {
        const auto center = view.origin + view.size * 0.5f;
        draw->AddCircle({center.x, center.y}, 4 * view.uiScale, IM_COL32_WHITE);
    }
    const auto camera = play ? play->renderCamera() : activeView();
    const auto transforms = play ? play->renderTransforms() : RenderTransforms{scene.transforms()};
    view.view = camera.view;
    view.tanHalfFov = glm::tan(glm::radians(camera.settings.verticalFovDegrees * 0.5f));
    view.nearPlane = camera.settings.nearPlane;
    draw->PushClipRect({view.origin.x, view.origin.y},
                       {view.origin.x + view.size.x, view.origin.y + view.size.y}, true);
    // Inspect the surface under the reticle, or the floor ahead when looking horizontally.
    std::optional<RaycastHit> probe;
    if (play)
    {
        const PhysicsQueryFilter filter{.exclude = CharacterSystem::controlledCharacter(scene)};
        for (float y : {0.5f, 0.85f})
        {
            const auto ray = Ray::fromViewport(view.view, {0.5f, y}, view.aspect, view.tanHalfFov);
            probe = play->physics().raycast(ray, 6.0f, filter);
            if (probe)
                break;
        }
    }
    using Type = RigidBodyComponent::Type;
    for (const auto& [entity, collider] : scene.components<ColliderComponent>())
    {
        if (!collider.enabled)
            continue;
        const auto world = transforms.world(entity);
        const auto* body = scene.tryGet<RigidBodyComponent>(entity);
        const auto type = body ? body->type : Type::Static;
        auto color = type == Type::Static ? green : type == Type::Dynamic ? blue : orange;
        if (collider.isTrigger)
            color = play && play->physics().isTriggerActive(entity) ? yellow : purple;
        if (play)
        {
            if (collider.shape == ColliderComponent::Shape::Mesh)
            {
                if (!probe || probe->entity != entity)
                    continue;
                const auto vertices =
                    play->physics().nearbyTriangles(entity, probe->position, 0.85f);
                for (size_t i = 0; i < vertices.size(); i += 3)
                    for (int j = 0; j < 3; ++j)
                        drawLine(view, vertices[i + j], vertices[i + (j + 1) % 3], color);
                continue;
            }
            if (const auto* state = play->characters().state(entity))
            {
                const auto shape = worldCollider(collider, world);
                if (!shape)
                    continue;
                const auto foot =
                    shape->pose.position - glm::vec3(0, shape->halfCylinder + shape->radius, 0);
                drawArrow(view, foot, foot - glm::vec3(0, CharacterController::floorSnap, 0),
                          yellow);
                for (const auto* contact : {&state->floor, &state->obstacle})
                {
                    if (!*contact)
                        continue;
                    const auto& hit = **contact;
                    drawArrow(view, hit.position, hit.position + hit.normal * 0.5f, cyan);
                    if (const auto p = view.project(hit.position))
                        draw->AddCircleFilled({p->x, p->y}, 3 * view.uiScale, yellow);
                }
                // Do not draw the inside of the player's own capsule over the first-person view.
                if (entity == CharacterSystem::controlledCharacter(scene))
                    continue;
            }
        }
        drawCollider(view, scene, entity, world, collider, color);
    }
    if (const auto& trace = physicsDebug_.lastTrace(); play && trace)
        drawTrace(view, *trace);
    draw->PopClipRect();
}
