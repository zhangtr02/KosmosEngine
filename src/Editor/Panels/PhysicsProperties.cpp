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

void drawShape(ColliderComponent& collider, const ModelComponent* model, bool character,
               bool allowMesh)
{
    constexpr const char* names[]{"Box", "Sphere", "Capsule", "Mesh"};
    const auto& style = ImGui::GetStyle();
    const float fitWidth =
        model && collider.shape != Shape::Mesh
            ? ImGui::CalcTextSize("Fit").x + 2 * style.FramePadding.x + style.ItemSpacing.x
            : 0.0f;
    ImGui::BeginDisabled(character);
    if (beginPropertyCombo({"Shape", "Local collision shape."}, "##Shape",
                           names[int(collider.shape)], fitWidth))
    {
        for (auto shape : {Shape::Box, Shape::Sphere, Shape::Capsule, Shape::Mesh})
            if (ImGui::Selectable(names[int(shape)], shape == collider.shape,
                                  shape == Shape::Mesh && !allowMesh ? ImGuiSelectableFlags_Disabled
                                                                     : 0) &&
                shape != collider.shape)
            {
                collider.shape = shape;
                if (shape == Shape::Mesh)
                    collider.center = {};
                else if (model)
                    fitCollider(collider, model->asset().bounds);
            }
        ImGui::EndCombo();
    }
    if (model && collider.shape != Shape::Mesh)
    {
        ImGui::SameLine();
        if (drawPropertyButton({"Fit", "Fit the collider to the model's rest bounds."}))
            fitCollider(collider, model->asset().bounds);
    }
    ImGui::EndDisabled();
    if (collider.shape == Shape::Mesh)
        return;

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

void drawLayers(const Property& property, uint32_t& bits)
{
    ImGui::PushID(property.label);
    ImGui::TextUnformatted(property.label);
    drawPropertyTooltip(property);
    const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
    const float width = (ImGui::GetContentRegionAvail().x - gap * 7) / 8;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {0, ImGui::GetStyle().FramePadding.y});
    for (int i = 0; i < 8; ++i)
    {
        if (i)
            ImGui::SameLine(0, gap);
        const uint32_t bit = 1u << i;
        const char label[]{char('1' + i), '\0'};
        const auto color = (bits & bit) ? ImGuiCol_Header : ImGuiCol_FrameBg;
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(color));
        if (ImGui::Button(label, {width, 0}))
            bits ^= bit;
        ImGui::PopStyleColor();
    }
    ImGui::PopStyleVar();
    ImGui::PopID();
}
} // namespace

void Editor::drawPhysicsProperties()
{
    auto* character = scene_.tryGet<CharacterControllerComponent>(selected_);
    if (character &&
        ImGui::CollapsingHeader("Character Controller", ImGuiTreeNodeFlags_DefaultOpen))
    {
        const auto before = *character;
        drawNumber({{"Move Speed", "Horizontal speed in meters per second."},
                    0.0f,
                    100.0f,
                    0.05f,
                    "%.2f m/s"},
                   character->moveSpeed);
        drawNumber(
            {{"Jump Height", "Height above the takeoff point."}, 0.0f, 100.0f, 0.01f, "%.2f m"},
            character->jumpHeight);
        drawNumber({{"Max Slope", "Steepest walkable surface."}, 0.0f, 89.0f, 0.5f, "%.1f deg"},
                   character->maxSlopeDegrees);
        dirty_ |= before != *character;
    }
    if (!ImGui::CollapsingHeader("Physics"))
        return;

    auto* body = scene_.tryGet<RigidBodyComponent>(selected_);
    auto* collider = scene_.tryGet<ColliderComponent>(selected_);
    const auto* model = scene_.tryGet<ModelComponent>(selected_);
    constexpr const char* types[]{"Static", "Dynamic", "Kinematic"};
    const char* label = body ? types[int(body->type)] : collider ? "Static" : "None";
    ImGui::BeginDisabled(character != nullptr);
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
            const bool disabled =
                collider && ((collider->isTrigger && type == Type::Dynamic) ||
                             (collider->shape == Shape::Mesh && type != Type::Static));
            if (!ImGui::Selectable(types[int(type)], current,
                                   disabled ? ImGuiSelectableFlags_Disabled : 0) ||
                current)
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
    ImGui::EndDisabled();
    if (!collider)
        return;
    if (body && body->type == Type::Dynamic)
        dirty_ |= drawNumber({{"Mass", "Mass in kilograms."}, 0.001f, 1e6f, 0.05f, "%.3f kg"},
                             body->mass);

    const auto before = *collider;
    ImGui::SeparatorText("Collider");
    const bool allowMesh = model && model->asset().scene->collisionMesh &&
                           (!body || body->type == Type::Static) && !collider->isTrigger;
    drawShape(*collider, model, character != nullptr, allowMesh);
    if (collider->shape == Shape::Mesh && model)
    {
        const auto* entry = engine_.physicsShapes().find(model->asset().id);
        if (entry && entry->mesh)
        {
            ImGui::Text("Triangles  %zu", entry->triangles);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Built in %.1f ms, %.2f MiB", entry->buildSeconds * 1000,
                                  double(entry->bytes) / 1048576);
        }
        else if (entry && !entry->error.empty())
            ImGui::TextWrapped("%s", entry->error.c_str());
        else
            ImGui::TextDisabled("Building...");
    }
    if (!worldCollider(*collider, scene_.transforms().world(selected_)))
        ImGui::TextWrapped("Colliders require nonzero scale and no shear.");

    ImGui::BeginDisabled(character || collider->shape == Shape::Mesh ||
                         (body && body->type == Type::Dynamic));
    drawPropertyCheckbox(
        {"Trigger", "Detect overlaps without blocking. Requires Static or Kinematic."},
        collider->isTrigger);
    ImGui::EndDisabled();
    if (ImGui::TreeNode("Collision"))
    {
        drawLayers({"Layer", "Layers this collider belongs to."}, collider->filter.layer);
        drawLayers({"Mask", "Layers to detect. Triggers use only their own mask."},
                   collider->filter.mask);
        ImGui::TreePop();
    }
    if (!collider->isTrigger)
    {
        ImGui::SeparatorText("Material");
        drawNumber({{"Friction", "Resistance to sliding."}, 0.0f, 1.0f, 0.01f, "%.2f"},
                   collider->material.friction);
        drawNumber({{"Restitution", "Bounciness on impact."}, 0.0f, 1.0f, 0.01f, "%.2f"},
                   collider->material.restitution);
    }
    dirty_ |= before != *collider;
}
