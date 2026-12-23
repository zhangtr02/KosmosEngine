#include "Scene.h"
#include "Scene/Systems/AnimationSystem.h"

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

void Scene::update(float deltaTime)
{
    AnimationSystem::update(std::get<ComponentMap<ModelComponent>>(components_), deltaTime);
    transforms_.update();
}
