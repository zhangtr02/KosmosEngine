#include "Scene.h"
#include "Scene/Systems/AnimationSystem.h"
#include <chrono>

Entity Scene::create(std::string name)
{
    Entity entity = entities_.create(std::move(name));
    try
    {
        transforms_.create(entity);
        return entity;
    }
    catch (...)
    {
        destroy(entity);
        throw;
    }
}

void Scene::destroy(Entity entity)
{
    if (!entities_.isAlive(entity))
        return;
    if (mainCamera_ == entity)
        mainCamera_ = {};
    transforms_.destroy(entity);
    std::apply(
        [entity](auto&... maps)
        {
            (maps.remove(entity), ...);
        },
        components_);
    entities_.destroy(entity);
}

void Scene::validateCameraController(Entity entity) const
{
    if (!tryGet<CameraComponent>(entity))
        throw std::invalid_argument("Camera controller requires a camera");
}

void Scene::validateRigidBody(Entity entity) const
{
    if (!tryGet<ColliderComponent>(entity))
        throw std::invalid_argument("Rigid body requires a collider");
}

void Scene::validateCharacterController(Entity entity) const
{
    const auto* body = tryGet<RigidBodyComponent>(entity);
    const auto* collider = tryGet<ColliderComponent>(entity);
    if (!body || body->type != BodyType::Kinematic || !collider || !collider->enabled ||
        collider->shape != ColliderShape::Capsule || collider->isTrigger)
        throw std::invalid_argument("Character requires an enabled solid kinematic capsule");
}

bool Scene::setMainCamera(Entity entity)
{
    if (entity && !tryGet<CameraComponent>(entity))
        return false;
    mainCamera_ = entity;
    return true;
}

void Scene::update(float deltaTime, SceneUpdateContext& frame)
{
    using Clock = std::chrono::steady_clock;
    using Milliseconds = std::chrono::duration<double, std::milli>;
    const auto start = Clock::now();
    AnimationSystem::update(std::get<ComponentMap<ModelComponent>>(components_), deltaTime,
                            frame.jobs);
    const auto animated = Clock::now();
    transforms_.update();
    frame.timings.animationMs += Milliseconds(animated - start).count();
    frame.timings.transformMs += Milliseconds(Clock::now() - animated).count();
}
