#pragma once

#include "ColliderGeometry.h"
#include "Scene/Components/RigidBodyComponent.h"
#include <cstdint>
#include <memory>

// Jolt types and allocations stay behind this boundary. Handles live for one world only.
class PhysicsWorld
{
  public:
    struct Body
    {
        uint32_t id;
    };

    explicit PhysicsWorld(uint32_t capacity);
    ~PhysicsWorld();
    Body createBody(const RigidBodyComponent& settings, const ColliderGeometry& collider,
                    const PhysicsMaterial& material);
    void removeBody(Body body);
    void setStaticPose(Body body, const BodyPose& pose);
    void moveKinematic(Body body, const BodyPose& pose, float dt);
    BodyPose pose(Body body) const;
    void step(float dt);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
