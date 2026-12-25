#include "PhysicsSystem.h"
#include "Physics/PhysicsShapeCache.h"
#include "Scene/Scene.h"

#include <algorithm>
#include <glm/gtc/matrix_transform.hpp>
#include <stdexcept>

namespace
{
glm::mat4 poseMatrix(const BodyPose& pose)
{
    auto matrix = glm::mat4_cast(pose.rotation);
    matrix[3] = glm::vec4(pose.position, 1.0f);
    return matrix;
}

ColliderGeometry geometry(const Scene& scene, Entity entity, const ColliderComponent& collider)
{
    auto result = worldCollider(collider, scene.transforms().world(entity));
    if (!result)
        throw std::runtime_error("Invalid or sheared collider on " + scene.entities().name(entity));
    return *result;
}
} // namespace

PhysicsSystem::PhysicsSystem(const Scene& scene, const PhysicsShapeCache* shapes)
{
    const auto count = std::ranges::count_if(scene.components<ColliderComponent>(),
                                             [](const auto& item)
                                             {
                                                 return item.second.enabled;
                                             });
    if (!count)
        return;

    world_ = std::make_unique<PhysicsWorld>(static_cast<uint32_t>(count));
    bindings_.reserve(count);
    // Parent-first order is also the order needed for dynamic world-to-local writeback.
    const auto& transforms = scene.transforms();
    auto order = transforms.roots();
    for (size_t i = 0; i < order.size(); ++i)
    {
        const auto entity = order[i];
        const auto& children = transforms.children(entity);
        order.insert(order.end(), children.begin(), children.end());
        const auto* collider = scene.tryGet<ColliderComponent>(entity);
        if (!collider || !collider->enabled)
            continue;
        const auto* body = scene.tryGet<RigidBodyComponent>(entity);
        const auto rigid = body ? *body : RigidBodyComponent{};
        const PhysicsBodySettings settings{.type = rigid.type,
                                           .mass = rigid.mass,
                                           .continuousCollision = rigid.continuousCollision,
                                           .isTrigger = collider->isTrigger,
                                           .material = collider->material,
                                           .filter = collider->filter};
        const auto shape = geometry(scene, entity, *collider);
        // Retain the render scale and the offset between the pivot and shape center.
        const auto bodyToEntity = glm::inverse(poseMatrix(shape.pose)) * transforms.world(entity);
        const PhysicsMesh* mesh = nullptr;
        if (collider->shape == ColliderShape::Mesh)
        {
            const auto* model = scene.tryGet<ModelComponent>(entity);
            const auto* entry = shapes && model ? shapes->find(model->asset().id) : nullptr;
            if (!entry || !entry->mesh)
                throw std::runtime_error(
                    scene.entities().name(entity) + ": " +
                    (entry && !entry->error.empty() ? entry->error : "Mesh collider not ready"));
            mesh = entry->mesh.get();
        }
        const auto handle = world_->createBody(entity, settings, shape, mesh);
        bodies_.emplace(entity, handle);
        if (settings.type == BodyType::Kinematic &&
            !scene.tryGet<CharacterControllerComponent>(entity))
            kinematicTargets_.emplace(entity, shape.pose);
        bindings_.push_back({entity, handle, bodyToEntity});
    }
}

std::vector<glm::vec3> PhysicsSystem::nearbyTriangles(Entity entity, glm::vec3 center,
                                                      float radius) const
{
    const auto* body = bodies_.tryGet(entity);
    return body ? world_->nearbyTriangles(*body, center, radius) : std::vector<glm::vec3>{};
}

std::optional<RaycastHit> PhysicsSystem::raycast(const Ray& ray, float maxDistance,
                                                 const PhysicsQueryFilter& filter) const
{
    return world_ ? world_->raycast(ray, maxDistance, filter) : std::nullopt;
}

std::optional<ShapeCastHit> PhysicsSystem::shapeCast(const ColliderGeometry& shape,
                                                     glm::vec3 displacement,
                                                     const PhysicsQueryFilter& filter) const
{
    return world_ ? world_->shapeCast(shape, displacement, filter) : std::nullopt;
}

std::vector<OverlapHit> PhysicsSystem::overlap(const ColliderGeometry& shape,
                                               const PhysicsQueryFilter& filter) const
{
    return world_ ? world_->overlap(shape, filter) : std::vector<OverlapHit>{};
}

const PhysicsWorld::Body* PhysicsSystem::dynamicBody(Entity entity) const
{
    const auto* body = bodies_.tryGet(entity);
    return body && body->type == BodyType::Dynamic ? body : nullptr;
}

bool PhysicsSystem::addForce(Entity entity, glm::vec3 force)
{
    const auto* body = dynamicBody(entity);
    if (!body)
        return false;
    world_->addForce(*body, force);
    return true;
}

bool PhysicsSystem::addImpulse(Entity entity, glm::vec3 impulse, std::optional<glm::vec3> point)
{
    const auto* body = dynamicBody(entity);
    if (!body)
        return false;
    world_->addImpulse(*body, impulse, point);
    return true;
}

bool PhysicsSystem::setLinearVelocity(Entity entity, glm::vec3 velocity)
{
    const auto* body = dynamicBody(entity);
    if (!body)
        return false;
    world_->setLinearVelocity(*body, velocity);
    return true;
}

glm::vec3 PhysicsSystem::linearVelocity(Entity entity) const
{
    const auto* body = bodies_.tryGet(entity);
    return body ? world_->linearVelocity(*body) : glm::vec3(0);
}

glm::vec3 PhysicsSystem::angularVelocity(Entity entity) const
{
    const auto* body = bodies_.tryGet(entity);
    return body ? world_->angularVelocity(*body) : glm::vec3(0);
}

glm::vec3 PhysicsSystem::pointVelocity(Entity entity, glm::vec3 point) const
{
    const auto* body = bodies_.tryGet(entity);
    return body ? world_->pointVelocity(*body, point) : glm::vec3(0);
}

glm::vec3 PhysicsSystem::kinematicDisplacement(Entity entity, glm::vec3 point) const
{
    const auto* target = kinematicTargets_.tryGet(entity);
    if (!target)
        return {};
    const auto current = world_->pose(*bodies_.tryGet(entity));
    const auto local = glm::conjugate(current.rotation) * (point - current.position);
    return target->position + target->rotation * local - point;
}

void PhysicsSystem::moveKinematic(Entity entity, const BodyPose& target, float dt)
{
    if (const auto* body = bodies_.tryGet(entity); body && body->type == BodyType::Kinematic)
    {
        if (auto* pose = kinematicTargets_.tryGet(entity))
            *pose = target;
        world_->moveKinematic(*body, target, dt);
    }
}

void PhysicsSystem::syncBodies(const Scene& scene, float dt)
{
    if (!world_)
        return;

    std::erase_if(bindings_,
                  [&](const Binding& binding)
                  {
                      const auto* collider = scene.tryGet<ColliderComponent>(binding.entity);
                      if (collider && collider->enabled)
                          return false;
                      world_->removeBody(binding.body);
                      bodies_.remove(binding.entity);
                      kinematicTargets_.remove(binding.entity);
                      return true;
                  });
    // A kinematic target gives Jolt a velocity, so it can carry or push dynamic objects.
    for (const auto& binding : bindings_)
    {
        // CharacterSystem submits its own target after sweeping against the environment.
        if (binding.body.type == BodyType::Dynamic ||
            scene.tryGet<CharacterControllerComponent>(binding.entity))
            continue;
        const auto& collider = *scene.tryGet<ColliderComponent>(binding.entity);
        const auto target = geometry(scene, binding.entity, collider).pose;
        if (binding.body.type == BodyType::Kinematic)
            moveKinematic(binding.entity, target, dt);
        else
            world_->setStaticPose(binding.body, target);
    }
}

void PhysicsSystem::step(Scene& scene, float dt)
{
    events_.clear();
    if (!world_)
        return;
    world_->step(dt, events_);
    for (const auto& event : events_)
    {
        if (event.type == PhysicsEventType::TriggerEnter)
        {
            if (auto* count = overlaps_.tryGet(event.first))
                ++*count;
            else
                overlaps_.emplace(event.first, 1u);
        }
        else if (event.type == PhysicsEventType::TriggerExit)
        {
            if (auto* count = overlaps_.tryGet(event.first); count && --*count == 0)
                overlaps_.remove(event.first);
        }
    }

    auto& transforms = scene.transforms();
    for (const auto& binding : bindings_)
    {
        if (binding.body.type != BodyType::Dynamic)
            continue;
        const auto world = poseMatrix(world_->pose(binding.body)) * binding.bodyToEntity;
        const auto parent = transforms.parent(binding.entity);
        const glm::dmat4 parentWorld(transforms.world(parent));
        Transform local;
        if (!local.setMatrix(glm::inverse(parentWorld) * glm::dmat4(world)))
            throw std::runtime_error("Invalid physics parent on " +
                                     scene.entities().name(binding.entity));
        transforms.setLocal(binding.entity, local);
    }
}
