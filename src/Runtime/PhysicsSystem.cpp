#include "PhysicsSystem.h"
#include "Scene/Scene.h"

#include <algorithm>
#include <glm/gtc/matrix_transform.hpp>
#include <stdexcept>

namespace
{
using Type = RigidBodyComponent::Type;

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

PhysicsSystem::PhysicsSystem(const Scene& scene)
{
    const auto count = scene.components<ColliderComponent>().size();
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
        if (!collider)
            continue;
        const auto* body = scene.tryGet<RigidBodyComponent>(entity);
        const auto settings = body ? *body : RigidBodyComponent{};
        const auto shape = geometry(scene, entity, *collider);
        // Retain the render scale and the offset between the pivot and shape center.
        const auto bodyToEntity = glm::inverse(poseMatrix(shape.pose)) * transforms.world(entity);
        bindings_.push_back({entity, world_->createBody(settings, shape, collider->material),
                             settings.type, bodyToEntity});
    }
}

void PhysicsSystem::update(Scene& scene, float dt)
{
    if (!world_)
        return;

    std::erase_if(bindings_,
                  [&](const Binding& binding)
                  {
                      if (scene.tryGet<ColliderComponent>(binding.entity))
                          return false;
                      world_->removeBody(binding.body);
                      return true;
                  });
    // A kinematic target gives Jolt a velocity, so it can carry or push dynamic objects.
    for (const auto& binding : bindings_)
    {
        if (binding.type == Type::Dynamic)
            continue;
        const auto& collider = *scene.tryGet<ColliderComponent>(binding.entity);
        const auto target = geometry(scene, binding.entity, collider).pose;
        if (binding.type == Type::Kinematic)
            world_->moveKinematic(binding.body, target, dt);
        else
            world_->setStaticPose(binding.body, target);
    }

    world_->step(dt);

    auto& transforms = scene.transforms();
    for (const auto& binding : bindings_)
    {
        if (binding.type != Type::Dynamic)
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
