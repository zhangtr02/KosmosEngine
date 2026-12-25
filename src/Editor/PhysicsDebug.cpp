#include "PhysicsDebug.h"
#include "Runtime/Simulation/PhysicsSystem.h"

void PhysicsDebug::applyPending(PhysicsSystem& physics, Entity exclude)
{
    constexpr float strength = 12.0f; // Newton-seconds
    for (const auto& ray : pending_)
    {
        auto& trace = last_.emplace(Trace{ray, physics.raycast(ray, range, {.exclude = exclude})});
        if (const auto& hit = trace.hit)
        {
            const auto impulse = glm::normalize(ray.direction) * strength;
            if (physics.addImpulse(hit->entity, impulse, hit->position))
                trace.impulse = impulse;
        }
    }
    pending_.clear();
}
