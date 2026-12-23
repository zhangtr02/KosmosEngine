#pragma once

#include "Physics/PhysicsQuery.h"
#include "Scene/Components/CharacterControllerComponent.h"
#include <optional>

class PhysicsSystem;

struct CharacterInput
{
    glm::vec3 direction{}; // World-space horizontal movement, at most unit length.
    bool jump = false;     // Press edge, not held.
};

struct CharacterState
{
    glm::vec3 velocity{};
    float coyoteRemaining = 0;
    float jumpBufferRemaining = 0;
    bool grounded = false;
    bool onWall = false;
    bool onCeiling = false;
    std::optional<ShapeCastHit> floor;
    std::optional<ShapeCastHit> obstacle;
};

// Moves one world-space capsule. The caller owns the transform and kinematic body.
namespace CharacterController
{
inline constexpr float floorSnap = 0.1f;
void moveAndSlide(CharacterState& state, ColliderGeometry& capsule,
                  const CharacterControllerComponent& settings, const CharacterInput& input,
                  const PhysicsSystem& physics, const PhysicsQueryFilter& filter, float dt);
} // namespace CharacterController
