#include "CharacterController.h"
#include "PhysicsSystem.h"

#include <algorithm>
#include <cmath>
#include <glm/trigonometric.hpp>

namespace
{
constexpr float margin = 0.001f;
constexpr glm::vec3 up{0, 1, 0};

bool consumeJump(CharacterState& state, bool pressed, float dt)
{
    constexpr float coyoteTime = 0.10f;
    constexpr float jumpBuffer = 0.12f;
    if (pressed)
        state.jumpBufferRemaining = jumpBuffer;

    // Ignore rounding residue after subtracting six 60 Hz steps from 0.1 s.
    constexpr float epsilon = 1e-6f;
    if (state.jumpBufferRemaining > epsilon && (state.grounded || state.coyoteRemaining > epsilon))
    {
        // A deliberate jump spends the grace period too, so a second tap cannot double jump.
        state.jumpBufferRemaining = 0;
        state.coyoteRemaining = 0;
        return true;
    }

    state.jumpBufferRemaining = std::max(0.0f, state.jumpBufferRemaining - dt);
    state.coyoteRemaining =
        state.grounded ? coyoteTime : std::max(0.0f, state.coyoteRemaining - dt);
    return false;
}

glm::vec3 slide(glm::vec3 motion, glm::vec3 normal)
{
    return motion - normal * std::min(0.0f, glm::dot(motion, normal));
}

// Resolve the deepest overlap first, then query again at the corrected position.
void recover(ColliderGeometry& capsule, const PhysicsSystem& physics,
             const PhysicsQueryFilter& filter)
{
    for (int i = 0; i < 4; ++i)
    {
        const auto hits = physics.overlap(capsule, filter);
        if (hits.empty())
            return;
        const auto deepest = std::ranges::max_element(hits, {}, &OverlapHit::penetrationDepth);
        capsule.pose.position += deepest->normal * (deepest->penetrationDepth + margin);
    }
}

// The floor probe uses the current physics pose. Carry the resulting contact to
// the platform's target pose, sweeping against everything except the support.
void ridePlatform(CharacterState& state, ColliderGeometry& capsule, const PhysicsSystem& physics,
                  PhysicsQueryFilter filter)
{
    auto& floor = *state.floor;
    auto motion = physics.kinematicDisplacement(floor.entity, floor.position);
    filter.excludeAlso = floor.entity;
    for (int i = 0; i < 3 && glm::length(motion) > 1e-6f; ++i)
    {
        const auto hit = physics.shapeCast(capsule, motion, filter);
        const auto step = hit ? motion * hit->fraction + hit->normal * margin : motion;
        capsule.pose.position += step;
        floor.position += step;
        if (!hit)
            break;
        state.obstacle = hit;
        if (hit->normal.y < -0.5f)
            state.onCeiling = true;
        else
            state.onWall = true;
        motion = slide(motion * (1.0f - hit->fraction), hit->normal);
    }
}
} // namespace

void CharacterController::moveAndSlide(CharacterState& state, ColliderGeometry& capsule,
                                       const CharacterControllerComponent& settings,
                                       const CharacterInput& input, const PhysicsSystem& physics,
                                       const PhysicsQueryFilter& filter, float dt)
{
    recover(capsule, physics, filter);
    // Allow for numerical noise on faces exactly at the slope limit.
    const float walkable = std::cos(glm::radians(settings.maxSlopeDegrees + 0.05f));
    const bool wasGrounded = state.grounded;
    const bool jump = consumeJump(state, input.jump && settings.jumpHeight > 0, dt);
    // Sample the takeoff point before clearing the previous floor. A descending
    // elevator must not shorten a jump.
    glm::vec3 supportVelocity{};
    if (wasGrounded && state.floor)
        supportVelocity = physics.pointVelocity(state.floor->entity, state.floor->position);
    const auto horizontal = glm::vec3(supportVelocity.x, 0, supportVelocity.z);
    if (jump && wasGrounded)
        state.inheritedVelocity = horizontal;
    const float vertical = jump ? std::sqrt(2 * PhysicsWorld::gravity * settings.jumpHeight) +
                                      std::max(0.0f, supportVelocity.y)
                                : state.velocity.y;
    state.grounded = state.onWall = state.onCeiling = false;
    state.floor.reset();
    state.obstacle.reset();
    state.wallHits.clear();
    state.velocity = input.direction * settings.moveSpeed + state.inheritedVelocity;
    state.velocity.y = wasGrounded && !jump ? 0.0f : vertical - PhysicsWorld::gravity * dt;
    auto remaining = state.velocity * dt;
    // Integrate constant gravity using the average vertical speed over this step.
    remaining.y = 0.5f * (vertical + state.velocity.y) * dt;
    auto& position = capsule.pose.position;

    constexpr int maxSlides = 6;
    for (int i = 0; i < maxSlides && glm::length(remaining) > 1e-6f; ++i)
    {
        const auto hit = physics.shapeCast(capsule, remaining, filter);
        if (!hit)
        {
            position += remaining;
            break;
        }

        // Stop just short of contact. Project only the untravelled part of this tick.
        const auto normal = hit->normal;
        const bool steep = normal.y > 0 && normal.y < walkable;
        // A steep face acts as a wall. Backing off along its normal would lift the feet.
        const auto separation = steep ? glm::normalize(glm::vec3(normal.x, 0, normal.z)) : normal;
        position += remaining * hit->fraction + separation * margin;
        remaining *= 1.0f - hit->fraction;
        if (normal.y >= walkable)
        {
            state.floor = hit;
            // Gravity must not make an idle character drift down a walkable ramp.
            remaining.y = std::max(0.0f, remaining.y);
            state.velocity.y = 0;
        }
        else
        {
            state.obstacle = hit;
            if (normal.y <= -walkable)
            {
                state.onCeiling = true;
                state.velocity.y = std::min(0.0f, state.velocity.y);
            }
            else
            {
                state.onWall = true;
                state.inheritedVelocity = slide(state.inheritedVelocity, separation);
                state.inheritedVelocity.y = 0;
                if (std::ranges::find(state.wallHits, hit->entity, &ShapeCastHit::entity) ==
                    state.wallHits.end())
                    state.wallHits.push_back(*hit);
                // Against a steep ramp, remove uphill input before projecting gravity.
                if (steep)
                {
                    remaining = slide(remaining, separation);
                    state.velocity = slide(state.velocity, separation);
                }
                state.velocity = slide(state.velocity, normal);
            }
        }
        remaining = slide(remaining, normal);
    }

    // A short probe handles landings. Only an already grounded character follows a drop.
    if (!jump && (wasGrounded || state.velocity.y <= 0))
    {
        const float reach = wasGrounded ? floorSnap + margin : 3 * margin;
        const auto floor = physics.shapeCast(capsule, -up * reach, filter);
        if (floor && floor->normal.y >= walkable)
        {
            position.y -= std::max(0.0f, floor->distance - margin);
            state.floor = floor;
            state.grounded = true;
            state.velocity.y = 0;
            state.inheritedVelocity = {};
            ridePlatform(state, capsule, physics, filter);
        }
    }
    if (wasGrounded && !state.grounded && !jump)
    {
        state.inheritedVelocity = horizontal;
        state.velocity.y += std::max(0.0f, supportVelocity.y);
    }
}
