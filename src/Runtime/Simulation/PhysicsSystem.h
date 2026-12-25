#pragma once

#include "Physics/PhysicsWorld.h"
#include "Scene/ComponentMap.h"
#include <span>
#include <vector>

class Scene;
class PhysicsShapeCache;

// Bind a play scene to one physics world. Bodies are created from the authored snapshot.
class PhysicsSystem
{
  public:
    explicit PhysicsSystem(const Scene& scene, const PhysicsShapeCache* shapes = nullptr);
    std::vector<glm::vec3> nearbyTriangles(Entity entity, glm::vec3 center, float radius) const;
    void syncBodies(const Scene& scene, float dt);
    void moveKinematic(Entity entity, const BodyPose& target, float dt);
    void step(Scene& scene, float dt);

    // Events of the last fixed step. Overlaps persist across steps and pauses.
    std::span<const PhysicsEvent> events() const { return events_; }
    bool isTriggerActive(Entity entity) const { return overlaps_.tryGet(entity) != nullptr; }

    std::optional<RaycastHit> raycast(const Ray& ray, float maxDistance,
                                      const PhysicsQueryFilter& filter = {}) const;
    std::optional<ShapeCastHit> shapeCast(const ColliderGeometry& shape, glm::vec3 displacement,
                                          const PhysicsQueryFilter& filter = {}) const;
    std::vector<OverlapHit> overlap(const ColliderGeometry& shape,
                                    const PhysicsQueryFilter& filter = {}) const;
    // World-space commands. Apply forces each tick and impulses once at the desired point.
    bool addForce(Entity entity, glm::vec3 force);
    bool addImpulse(Entity entity, glm::vec3 impulse, std::optional<glm::vec3> point = {});
    bool setLinearVelocity(Entity entity, glm::vec3 velocity);
    glm::vec3 linearVelocity(Entity entity) const;
    glm::vec3 angularVelocity(Entity entity) const;
    glm::vec3 pointVelocity(Entity entity, glm::vec3 point) const;
    // Between syncBodies and step, queries still see the old kinematic pose.
    glm::vec3 kinematicDisplacement(Entity entity, glm::vec3 point) const;

  private:
    struct Binding
    {
        Entity entity;
        PhysicsWorld::Body body;
        glm::mat4 bodyToEntity;
    };

    const PhysicsWorld::Body* dynamicBody(Entity entity) const;

    std::unique_ptr<PhysicsWorld> world_;
    ComponentMap<PhysicsWorld::Body> bodies_;
    std::vector<Binding> bindings_;
    ComponentMap<BodyPose> kinematicTargets_;
    std::vector<PhysicsEvent> events_;
    ComponentMap<unsigned> overlaps_;
};
