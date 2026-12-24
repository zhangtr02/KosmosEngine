#include "MotionSystem.h"
#include "Scene/Scene.h"

#include <cmath>
#include <numbers>

bool MotionSystem::isActive(const Scene& scene, Entity entity)
{
    const auto* motion = scene.tryGet<MotionComponent>(entity);
    if (!motion || !motion->enabled || !(motion->period > 0) ||
        scene.tryGet<CharacterControllerComponent>(entity))
        return false;

    // A transform can move on its own. With a collider, only kinematic bodies accept targets.
    const auto* collider = scene.tryGet<ColliderComponent>(entity);
    if (!collider)
        return true;
    const auto* body = scene.tryGet<RigidBodyComponent>(entity);
    return collider->enabled && body && body->type == RigidBodyComponent::Type::Kinematic;
}

void MotionSystem::update(Scene& scene, double time)
{
    auto& transforms = scene.transforms();
    for (const auto& [entity, motion] : scene.components<MotionComponent>())
    {
        if (!isActive(scene, entity))
            continue;

        auto* origin = origins_.tryGet(entity);
        if (!origin)
            origin = &origins_.emplace(entity, transforms.local(entity));

        // Evaluate from the initial pose so reversing at either endpoint never accumulates drift.
        const double cycles = time / motion.period;
        const float travel = float(0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * cycles));
        auto local = *origin;
        local.position += motion.translation * travel;
        for (int axis = 0; axis < 3; ++axis)
            local.rotation[axis] += float(std::fmod(motion.rotation[axis] * cycles, 360.0));
        transforms.setLocal(entity, local);
    }
}
