#include "Core/Physics/ColliderGeometry.h"
#include "Editor/UI/PropertyWidgets.h"
#include "Inspector.h"
#include "Physics/PhysicsShapeCache.h"

#include <algorithm>
#include <imgui.h>

using namespace PropertyWidgets;

namespace
{
constexpr const char* enableHint = "Select a body type to enable physics.";
constexpr const char* staticMeshHint = "Mesh requires Static.";

Property colliderField(const ColliderComponent& collider, const char* label, const char* hint)
{
    return {label, collider.enabled ? hint : enableHint};
}

bool physicsOption(const char* label, bool selected, const char* disabledReason)
{
    const bool clicked = ImGui::Selectable(label, selected,
                                           disabledReason ? ImGuiSelectableFlags_Disabled
                                                          : ImGuiSelectableFlags_None);
    if (disabledReason)
        drawPropertyTooltip({label, disabledReason});
    return clicked && !selected;
}

const char* meshRestriction(const ModelComponent* model, BodyType type, bool trigger)
{
    if (!model || !model->asset().scene->collisionMesh)
        return "Mesh requires a model with collision triangles.";
    if (type != BodyType::Static)
        return staticMeshHint;
    if (trigger)
        return "Turn off Trigger to use Mesh.";
    return nullptr;
}

void fitCollider(ColliderComponent& collider, const Aabb& bounds)
{
    collider.center = bounds.center();
    collider.size = glm::max(bounds.extent() * 2.0f, glm::vec3(0.001f));
    const auto size = collider.size;
    const float diameter = collider.shape == ColliderShape::Sphere
                               ? std::max({size.x, size.y, size.z})
                               : std::max(size.x, size.z);
    collider.radius = std::max(0.001f, diameter * 0.5f);
    collider.height = std::max(size.y, 2.0f * collider.radius);
}

void drawShape(ColliderComponent& collider, const ModelComponent* model, bool character,
               BodyType type)
{
    constexpr const char* names[]{"Box", "Sphere", "Capsule", "Mesh"};
    const auto& style = ImGui::GetStyle();
    const float fitWidth =
        model && collider.shape != ColliderShape::Mesh
            ? ImGui::CalcTextSize("Fit").x + 2 * style.FramePadding.x + style.ItemSpacing.x
            : 0.0f;
    ImGui::BeginDisabled(character);
    const char* hint = character ? "Characters require Capsule." : "Local collision shape.";
    if (beginPropertyCombo(colliderField(collider, "Shape", hint), "##Shape",
                           names[int(collider.shape)], fitWidth))
    {
        const char* meshReason = meshRestriction(model, type, collider.isTrigger);
        for (auto shape : {ColliderShape::Box, ColliderShape::Sphere, ColliderShape::Capsule,
                           ColliderShape::Mesh})
            if (physicsOption(names[int(shape)], shape == collider.shape,
                              shape == ColliderShape::Mesh ? meshReason : nullptr))
            {
                collider.shape = shape;
                if (shape == ColliderShape::Mesh)
                    collider.center = {};
                else if (model)
                    fitCollider(collider, model->asset().bounds);
            }
        ImGui::EndCombo();
    }
    if (model && collider.shape != ColliderShape::Mesh)
    {
        ImGui::SameLine();
        if (drawPropertyButton(
                colliderField(collider, "Fit",
                              character ? hint : "Fit the collider to the model's rest bounds.")))
            fitCollider(collider, model->asset().bounds);
    }
    ImGui::EndDisabled();
    if (collider.shape == ColliderShape::Mesh)
        return;

    drawNumber({colliderField(collider, "Center", "Local offset from the object pivot."), 0.0f,
                0.0f, 0.01f, "%.3f"},
               collider.center.x, 3);
    if (collider.shape == ColliderShape::Box)
        drawNumber({colliderField(collider, "Size", "Full local dimensions."), 0.001f, 1e6f, 0.01f,
                    "%.3f"},
                   collider.size.x, 3);
    else
    {
        drawNumber(
            {colliderField(collider, "Radius", "Local radius."), 0.001f, 1e6f, 0.01f, "%.3f"},
            collider.radius);
        if (collider.shape == ColliderShape::Capsule)
        {
            if (collider.enabled)
                collider.height = std::max(collider.height, 2.0f * collider.radius);
            drawNumber(
                {colliderField(collider, "Height", "Total length along Y, including both caps."),
                 2.0f * collider.radius, 2e6f, 0.01f, "%.3f"},
                collider.height);
        }
    }
}

bool drawMotion(Scene& scene, Entity entity)
{
    ImGui::PushID("Motion");
    auto* motion = scene.tryGet<MotionComponent>(entity);
    bool enabled = motion && motion->enabled;
    drawPropertyCheckbox({"Motion", "Animate this transform during Play."}, enabled);
    const bool changed = enabled != (motion && motion->enabled);
    if (enabled && !motion)
        motion = &scene.add<MotionComponent>(entity);
    if (motion)
        motion->enabled = enabled;
    if (!enabled)
    {
        ImGui::PopID();
        return changed;
    }
    const auto before = *motion;
    drawNumber({{"Translation", "Offset at the far end of the round trip, in parent space."},
                -1e4f,
                1e4f,
                0.01f,
                "%.2f"},
               motion->translation.x, 3);
    drawNumber({{"Rotation", "Continuous rotation in degrees per cycle."},
                -3600.0f,
                3600.0f,
                1.0f,
                "%.1f"},
               motion->rotation.x, 3);
    drawNumber({{"Period", "Duration of a full cycle."}, 0.1f, 3600.0f, 0.05f, "%.2f s"},
               motion->period);
    ImGui::PopID();
    return changed || before != *motion;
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
        drawPropertyTooltip(property);
        ImGui::PopStyleColor();
    }
    ImGui::PopStyleVar();
    ImGui::PopID();
}
} // namespace

void Inspector::drawPhysicsProperties(Scene& scene, Entity entity)
{
    auto* character = scene.tryGet<CharacterControllerComponent>(entity);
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
        editing_.markModified(before != *character);
    }
    if (!ImGui::CollapsingHeader("Physics"))
        return;

    auto* body = scene.tryGet<RigidBodyComponent>(entity);
    auto* collider = scene.tryGet<ColliderComponent>(entity);
    const auto* model = scene.tryGet<ModelComponent>(entity);
    constexpr const char* types[]{"Static", "Dynamic", "Kinematic"};
    const bool enabled = collider && collider->enabled;
    const auto previousType = body ? body->type : BodyType::Static;
    const char* label = enabled ? types[int(previousType)] : "None";
    const char* bodyHint =
        character  ? "Characters require Kinematic."
        : !enabled ? enableHint
                   : "Static stays fixed. Dynamic uses physics. Kinematic follows its transform.";
    ImGui::BeginDisabled(character != nullptr);
    if (beginPropertyCombo({"Body", bodyHint}, "##Body", label))
    {
        if (ImGui::Selectable("None", !enabled) && enabled)
        {
            collider->enabled = false;
            editing_.markModified();
        }
        drawPropertyTooltip({"None", "Disable physics without clearing settings."});
        for (auto type : {BodyType::Static, BodyType::Dynamic, BodyType::Kinematic})
        {
            const char* reason = nullptr;
            if (collider && collider->shape == ColliderShape::Mesh && type != BodyType::Static)
                reason = staticMeshHint;
            else if (collider && collider->isTrigger && type == BodyType::Dynamic)
                reason = "Turn off Trigger to use Dynamic.";
            if (!physicsOption(types[int(type)], enabled && type == previousType, reason))
                continue;
            if (!collider)
            {
                collider = &scene.add<ColliderComponent>(entity);
                if (model)
                    fitCollider(*collider, model->asset().bounds);
            }
            collider->enabled = true;
            // A collider without a rigid body is already static.
            if (!body && type != BodyType::Static)
                body = &scene.add<RigidBodyComponent>(entity);
            if (body)
                body->type = type;
            editing_.markModified();
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    if (!collider)
        return;
    const auto type = body ? body->type : BodyType::Static;
    ImGui::BeginDisabled(!collider->enabled);
    if (type == BodyType::Kinematic && !character)
        editing_.markModified(drawMotion(scene, entity));
    if (type == BodyType::Dynamic)
    {
        const auto previous = *body;
        drawNumber({colliderField(*collider, "Mass", "Mass in kilograms."), 0.001f, 1e6f, 0.05f,
                    "%.3f kg"},
                   body->mass);
        drawPropertyCheckbox(
            colliderField(*collider, "CCD",
                          "Sweep fast bodies to reduce tunneling through thin surfaces."),
            body->continuousCollision);
        editing_.markModified(previous != *body);
    }

    const auto before = *collider;
    ImGui::SeparatorText("Collider");
    drawShape(*collider, model, character != nullptr, type);
    if (collider->enabled && collider->shape == ColliderShape::Mesh && model)
    {
        const auto* entry = shapes_.find(model->asset().id);
        if (entry && entry->mesh)
        {
            ImGui::Text("Triangles  %zu", entry->triangles);
            if (ImGui::IsItemHovered())
            {
                using Source = PhysicsShapeCache::Source;
                const char* status = entry->source == Source::Hit     ? "Cache hit"
                                     : entry->source == Source::Built ? "Cache miss"
                                                                      : "Cache write failed";
                ImGui::SetTooltip("%s, %.1f ms total, %.1f ms cook, %.2f MiB", status,
                                  entry->totalSeconds * 1000, entry->buildSeconds * 1000,
                                  double(entry->bytes) / 1048576);
            }
        }
        else if (entry && !entry->error.empty())
            ImGui::TextWrapped("%s", entry->error.c_str());
        else
            ImGui::TextDisabled("Building...");
    }
    if (collider->enabled && !worldCollider(*collider, scene.transforms().world(entity)))
        ImGui::TextWrapped("Colliders require nonzero scale and no shear.");

    const char* triggerReason = nullptr;
    if (character)
        triggerReason = "Characters require solid colliders.";
    else if (collider->shape == ColliderShape::Mesh)
        triggerReason = "Mesh cannot be a trigger.";
    else if (type == BodyType::Dynamic)
        triggerReason = "Dynamic bodies cannot be triggers.";
    ImGui::BeginDisabled(triggerReason != nullptr);
    drawPropertyCheckbox(
        colliderField(*collider, "Trigger",
                      triggerReason ? triggerReason : "Detect overlaps without blocking."),
        collider->isTrigger);
    ImGui::EndDisabled();
    if (ImGui::TreeNode("Collision"))
    {
        drawLayers(colliderField(*collider, "Layer", "Layers this collider belongs to."),
                   collider->filter.layer);
        drawLayers(
            colliderField(*collider, "Mask", "Layers to detect. Triggers use only their own mask."),
            collider->filter.mask);
        ImGui::TreePop();
    }
    if (!collider->isTrigger)
    {
        ImGui::SeparatorText("Material");
        drawNumber({colliderField(*collider, "Friction", "Resistance to sliding."), 0.0f, 1.0f,
                    0.01f, "%.2f"},
                   collider->material.friction);
        drawNumber({colliderField(*collider, "Restitution", "Bounciness on impact."), 0.0f, 1.0f,
                    0.01f, "%.2f"},
                   collider->material.restitution);
    }
    ImGui::EndDisabled();
    editing_.markModified(before != *collider);
}
