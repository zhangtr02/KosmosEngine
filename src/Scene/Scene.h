#pragma once

#include "ComponentMap.h"
#include "Core/SceneRenderSettings.h"
#include "EntityManager.h"
#include "Scene/Components/LightComponent.h"
#include "Scene/Components/ModelComponent.h"
#include "Scene/Systems/TransformSystem.h"
#include <stdexcept>
#include <tuple>
#include <utility>

class Scene
{
  public:
    Scene() = default;
    explicit Scene(const SceneRenderSettings& defaults) : rendering(defaults) {}
    SceneRenderSettings rendering;

    Entity create(std::string name);
    void destroy(Entity entity);
    const EntityManager& entities() const { return entities_; }
    TransformSystem& transforms() { return transforms_; }
    const TransformSystem& transforms() const { return transforms_; }

    template <typename T, typename... Args> T& add(Entity entity, Args&&... args)
    {
        if (!entities_.isAlive(entity))
            throw std::invalid_argument("Invalid scene entity");
        return std::get<ComponentMap<T>>(components_).emplace(entity, std::forward<Args>(args)...);
    }
    template <typename T> void remove(Entity entity)
    {
        std::get<ComponentMap<T>>(components_).remove(entity);
    }
    template <typename T> T* tryGet(Entity entity)
    {
        return std::get<ComponentMap<T>>(components_).tryGet(entity);
    }
    template <typename T> const T* tryGet(Entity entity) const
    {
        return components<T>().tryGet(entity);
    }
    template <typename T> const ComponentMap<T>& components() const
    {
        return std::get<ComponentMap<T>>(components_);
    }
    void update(float deltaTime);

  private:
    EntityManager entities_;
    TransformSystem transforms_;
    // Register optional components here. Destruction visits all registered maps.
    std::tuple<ComponentMap<ModelComponent>, ComponentMap<LightComponent>> components_;
};
