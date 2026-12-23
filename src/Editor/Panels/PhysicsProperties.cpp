#include "Editor/Editor.h"
#include "Physics/ColliderGeometry.h"
#include "PropertyWidgets.h"

#include <algorithm>
#include <imgui.h>

using namespace PropertyWidgets;

namespace
{
using Shape = ColliderComponent::Shape;
using Type = RigidBodyComponent::Type;

void fitCollider(ColliderComponent& collider, const Aabb& bounds)
{
    collider.center = bounds.center();
    collider.size = glm::max(bounds.extent() * 2.0f, glm::vec3(0.001f));
    const auto size = collider.size;
    const float diameter = collider.shape == Shape::Sphere ? std::max({size.x, size.y, size.z})
                                                           : std::max(size.x, size.z);
    collider.radius = std::max(0.001f, diameter * 0.5f);
    collider.height = std::max(size.y, 2.0f * collider.radius);
}

void drawShape(ColliderComponent& collider, const ModelComponent* model)
{
    constexpr const char* names[]{"Box", "Sphere", "Capsule"};
    const auto& style = ImGui::GetStyle();
    const float fitWidth =
        model ? ImGui::CalcTextSize("Fit").x + 2 * style.FramePadding.x + style.ItemSpacing.x
              : 0.0f;
    if (beginPropertyCombo({"Shape", "Local collision shape."}, "##Shape",
                           names[int(collider.shape)], fitWidth))
    {
        for (auto shape : {Shape::Box, Shape::Sphere, Shape::Capsule})
            if (ImGui::Selectable(names[int(shape)], shape == collider.shape) &&
                shape != collider.shape)
            {
                collider.shape = shape;
                if (model)
                    fitCollider(collider, model->asset().bounds);
            }
        ImGui::EndCombo();
    }
    if (model)
    {
        ImGui::SameLine();
        if (drawPropertyButton({"Fit", "Fit the collider to the model's rest bounds."}))
            fitCollider(collider, model->asset().bounds);
    }
    drawNumber({{"Center", "Local offset from the object pivot."}, 0.0f, 0.0f, 0.01f, "%.3f"},
               collider.center.x, 3);
    if (collider.shape == Shape::Box)
        drawNumber({{"Size", "Full local dimensions."}, 0.001f, 1e6f, 0.01f, "%.3f"},
                   collider.size.x, 3);
    else
    {
        drawNumber({{"Radius", "Local radius."}, 0.001f, 1e6f, 0.01f, "%.3f"}, collider.radius);
        if (collider.shape == Shape::Capsule)
        {
            collider.height = std::max(collider.height, 2.0f * collider.radius);
            drawNumber({{"Height", "Total length along Y, including both caps."},
                        2.0f * collider.radius,
                        2e6f,
                        0.01f,
                        "%.3f"},
                       collider.height);
        }
    }
}
} // namespace

void Editor::drawPhysicsProperties()
{
    if (!ImGui::CollapsingHeader("Physics"))
        return;

    auto* body = scene_.tryGet<RigidBodyComponent>(selected_);
    auto* collider = scene_.tryGet<ColliderComponent>(selected_);
    const auto* model = scene_.tryGet<ModelComponent>(selected_);
    constexpr const char* types[]{"Static", "Dynamic", "Kinematic"};
    const char* label = body ? types[int(body->type)] : collider ? "Static" : "None";
    if (beginPropertyCombo(
            {"Body", "Static stays fixed. Dynamic uses physics. Kinematic follows its transform."},
            "##Body", label))
    {
        if (ImGui::Selectable("None", !collider) && (body || collider))
        {
            scene_.remove<ColliderComponent>(selected_);
            body = nullptr;
            collider = nullptr;
            dirty_ = true;
        }
        for (auto type : {Type::Static, Type::Dynamic, Type::Kinematic})
        {
            const bool current = collider && type == (body ? body->type : Type::Static);
            if (!ImGui::Selectable(types[int(type)], current) || current)
                continue;
            if (!collider)
            {
                collider = &scene_.add<ColliderComponent>(selected_);
                if (model)
                    fitCollider(*collider, model->asset().bounds);
            }
            if (!body)
                body = &scene_.add<RigidBodyComponent>(selected_);
            body->type = type;
            dirty_ = true;
        }
        ImGui::EndCombo();
    }
    if (!collider)
        return;
    if (body && body->type == Type::Dynamic)
        dirty_ |= drawNumber({{"Mass", "Mass in kilograms."}, 0.001f, 1e6f, 0.05f, "%.3f kg"},
                             body->mass);

    const auto before = *collider;
    ImGui::SeparatorText("Collider");
    drawShape(*collider, model);
    if (!worldCollider(*collider, scene_.transforms().world(selected_)))
        ImGui::TextWrapped("Colliders require nonzero scale and no shear.");

    ImGui::SeparatorText("Material");
    drawNumber({{"Friction", "Resistance to sliding."}, 0.0f, 1.0f, 0.01f, "%.2f"},
               collider->material.friction);
    drawNumber({{"Restitution", "Bounciness on impact."}, 0.0f, 1.0f, 0.01f, "%.2f"},
               collider->material.restitution);
    dirty_ |= before != *collider;
}
