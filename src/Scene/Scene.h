#pragma once

#include "ComponentMap.h"
#include "Core/Rendering/SceneRenderSettings.h"
#include "Core/SceneTimings.h"
#include "EntityManager.h"
#include "Scene/Components/CameraComponent.h"
#include "Scene/Components/CameraControllerComponent.h"
#include "Scene/Components/CharacterControllerComponent.h"
#include "Scene/Components/ColliderComponent.h"
#include "Scene/Components/LightComponent.h"
#include "Scene/Components/ModelComponent.h"
#include "Scene/Components/MotionComponent.h"
#include "Scene/Components/RigidBodyComponent.h"
#include "Scene/Systems/TransformSystem.h"
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <utility>

class JobSystem;

struct SceneUpdateContext
{
    JobSystem& jobs;
    SceneTimings timings;
};

class Scene
{
  public:
    Scene() = default;
    explicit Scene(const SceneRenderSettings& defaults) : rendering(defaults) {}
    Scene(Scene&&) = default;
    Scene& operator=(Scene&&) = default;
    // Preserve IDs and hierarchy, including gaps and unsaved edits.
    Scene clone() const { return Scene(*this); }

    SceneRenderSettings rendering;

    Entity create(std::string name);
    void destroy(Entity entity);
    const EntityManager& entities() const { return entities_; }
    TransformSystem& transforms() { return transforms_; }
    const TransformSystem& transforms() const { return transforms_; }

    template <typename T, typename... Args> T& add(Entity entity, Args&&... args)
    {
        if constexpr (std::is_same_v<T, CameraControllerComponent>)
            validateCameraController(entity);
        if constexpr (std::is_same_v<T, RigidBodyComponent>)
            validateRigidBody(entity);
        if constexpr (std::is_same_v<T, CharacterControllerComponent>)
            validateCharacterController(entity);
        if (!entities_.isAlive(entity))
            throw std::invalid_argument("Invalid scene entity");
        return std::get<ComponentMap<T>>(components_).emplace(entity, std::forward<Args>(args)...);
    }
    template <typename T> void remove(Entity entity)
    {
        std::get<ComponentMap<T>>(components_).remove(entity);
        if constexpr (std::is_same_v<T, ColliderComponent>)
            remove<RigidBodyComponent>(entity);
        if constexpr (std::is_same_v<T, RigidBodyComponent>)
            remove<CharacterControllerComponent>(entity);
        if constexpr (std::is_same_v<T, CameraComponent>)
        {
            remove<CameraControllerComponent>(entity);
            if (mainCamera_ == entity)
                mainCamera_ = {};
        }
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
    Entity mainCamera() const { return mainCamera_; }
    bool setMainCamera(Entity entity);
    void update(float deltaTime, SceneUpdateContext& frame);

  private:
    Scene(const Scene&) = default;
    void validateCameraController(Entity entity) const;
    void validateRigidBody(Entity entity) const;
    void validateCharacterController(Entity entity) const;

    Entity mainCamera_;
    EntityManager entities_;
    TransformSystem transforms_;
    // Register optional components here. Destruction visits all registered maps.
    std::tuple<ComponentMap<ModelComponent>, ComponentMap<LightComponent>,
               ComponentMap<CameraComponent>, ComponentMap<CameraControllerComponent>,
               ComponentMap<RigidBodyComponent>, ComponentMap<ColliderComponent>,
               ComponentMap<CharacterControllerComponent>, ComponentMap<MotionComponent>>
        components_;
};
