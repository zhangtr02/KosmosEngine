#pragma once

#include "Physics/PhysicsWorld.h"
#include "Scene/Entity.h"
#include <vector>

class Scene;

// Bind a play scene to one physics world. Bodies are created from the authored snapshot.
class PhysicsSystem
{
  public:
    explicit PhysicsSystem(const Scene& scene);
    void update(Scene& scene, float dt);

  private:
    struct Binding
    {
        Entity entity;
        PhysicsWorld::Body body;
        RigidBodyComponent::Type type;
        glm::mat4 bodyToEntity;
    };

    std::unique_ptr<PhysicsWorld> world_;
    std::vector<Binding> bindings_;
};
