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

bool Scene::setMainCamera(Entity entity)
{
    if (entity && !tryGet<CameraComponent>(entity))
        return false;
    mainCamera_ = entity;
    return true;
}

void Scene::update(float deltaTime, SceneUpdate& frame)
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
