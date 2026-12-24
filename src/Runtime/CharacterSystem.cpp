#include "CharacterSystem.h"
#include "FreeFlightController.h"
#include "Input/Input.h"
#include "PhysicsSystem.h"
#include "Scene/Scene.h"

#include <algorithm>
#include <glm/gtc/matrix_transform.hpp>
#include <stdexcept>

namespace
{
CharacterInput readPlayerInput(Scene& scene, Entity player, const Input& input)
{
    const auto controls = FlightInput::from(input);
    auto& transforms = scene.transforms();
    auto body = transforms.local(player);
    auto camera = transforms.local(scene.mainCamera());
    constexpr float sensitivity = 0.1f;
    body.rotation.y -= controls.look.x * sensitivity;
    camera.rotation.x =
        std::clamp(camera.rotation.x - controls.look.y * sensitivity, -89.0f, 89.0f);
    transforms.setLocal(player, body);
    transforms.setLocal(scene.mainCamera(), camera);

    auto forward = -glm::vec3(transforms.world(scene.mainCamera())[2]);
    forward.y = 0;
    forward = glm::normalize(forward);
    const auto right = glm::cross(forward, glm::vec3(0, 1, 0));
    const auto direction = forward * controls.movement.z + right * controls.movement.x;
    return {direction / std::max(1.0f, glm::length(direction)), input.isPressed(Key::Space)};
}

void pushBodies(const Scene& scene, PhysicsSystem& physics, const CharacterState& state,
                glm::vec3 desiredVelocity, float dt)
{
    constexpr float maxForce = 80.0f; // N
    constexpr float maxSpeed = 2.0f;  // m/s
    for (const auto& hit : state.wallHits)
    {
        const auto* body = scene.tryGet<RigidBodyComponent>(hit.entity);
        if (!body || body->type != RigidBodyComponent::Type::Dynamic)
            continue;

        // Push through the center of mass. Don't convert gravity or platform motion into a push.
        const auto direction = glm::normalize(glm::vec3(-hit.normal.x, 0, -hit.normal.z));
        const float target = std::min(maxSpeed, glm::dot(desiredVelocity, direction));
        if (!(target > 0))
            continue;
        const float speed = glm::dot(physics.linearVelocity(hit.entity), direction);
        const float impulse = std::clamp(body->mass * (target - speed), 0.0f, maxForce * dt);
        if (impulse > 0)
            physics.addImpulse(hit.entity, direction * impulse);
    }
}
} // namespace

Entity CharacterSystem::controlledCharacter(const Scene& scene)
{
    if (!scene.mainCamera())
        return {};
    const auto parent = scene.transforms().parent(scene.mainCamera());
    return scene.tryGet<CharacterControllerComponent>(parent) ? parent : Entity{};
}

void CharacterSystem::releaseInput()
{
    for (auto& [entity, state] : states_)
        state.jumpBufferRemaining = 0;
}

void CharacterSystem::update(Scene& scene, PhysicsSystem& physics, const Input* input, float dt)
{
    const auto player = controlledCharacter(scene);
    auto& transforms = scene.transforms();
    for (const auto& [entity, settings] : scene.components<CharacterControllerComponent>())
    {
        const auto command =
            entity == player && input ? readPlayerInput(scene, player, *input) : CharacterInput{};
        const auto& collider = *scene.tryGet<ColliderComponent>(entity);
        const auto world = transforms.world(entity);
        auto capsule = worldCollider(collider, world);
        if (!capsule || glm::normalize(glm::vec3(world[1])).y < 0.9999f)
            throw std::runtime_error("Character requires an upright capsule: " +
                                     scene.entities().name(entity));

        auto* state = states_.tryGet(entity);
        if (!state)
            state = &states_.emplace(entity);

        const auto start = capsule->pose.position;
        const PhysicsQueryFilter filter{collider.filter.mask, entity};
        CharacterController::moveAndSlide(*state, *capsule, settings, command, physics, filter, dt);

        pushBodies(scene, physics, *state, command.direction * settings.moveSpeed, dt);

        // The entity pivot may be at the feet. Apply just the world-space delta.
        const glm::mat3 parent(transforms.world(transforms.parent(entity)));
        auto local = transforms.local(entity);
        local.position += glm::inverse(parent) * (capsule->pose.position - start);
        transforms.setLocal(entity, local);
        physics.moveKinematic(entity, capsule->pose, dt);
    }
}
