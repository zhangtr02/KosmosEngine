#pragma once

#include "ColliderGeometry.h"
#include "PhysicsQuery.h"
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
        RigidBodyComponent::Type type;
    };

    explicit PhysicsWorld(uint32_t capacity);
    ~PhysicsWorld();
    Body createBody(Entity entity, const RigidBodyComponent& settings,
                    const ColliderGeometry& collider, const PhysicsMaterial& material);
    void removeBody(Body body);
    void setStaticPose(Body body, const BodyPose& pose);
    void moveKinematic(Body body, const BodyPose& pose, float dt);
    BodyPose pose(Body body) const;
    std::optional<RaycastHit> raycast(const Ray& ray, float maxDistance) const;
    void addForce(Body body, glm::vec3 force);
    void addImpulse(Body body, glm::vec3 impulse, std::optional<glm::vec3> point);
    void setLinearVelocity(Body body, glm::vec3 velocity);
    glm::vec3 linearVelocity(Body body) const;
    glm::vec3 angularVelocity(Body body) const;
    void step(float dt);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
