#include "PhysicsWorld.h"

// Jolt requires its platform definitions before every other Jolt header.
#include <Jolt/Jolt.h>

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/BroadPhase/ObjectVsBroadPhaseLayerFilterTable.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/ObjectLayerPairFilterTable.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace
{
// Jolt's factory and registered types are process-wide, even with multiple play sessions.
struct JoltLibrary
{
    JoltLibrary()
    {
        JPH::RegisterDefaultAllocator();
        JPH::Factory::sInstance = new JPH::Factory;
        JPH::RegisterTypes();
    }
    ~JoltLibrary()
    {
        JPH::UnregisterTypes();
        delete JPH::Factory::sInstance;
        JPH::Factory::sInstance = nullptr;
    }
};

constexpr JPH::ObjectLayer fixedLayer = 0;
constexpr JPH::ObjectLayer movingLayer = 1;

JPH::Vec3 toJolt(glm::vec3 v) { return {v.x, v.y, v.z}; }
glm::vec3 fromJolt(JPH::Vec3 v) { return {v.GetX(), v.GetY(), v.GetZ()}; }
JPH::Quat toJolt(glm::quat q) { return {q.x, q.y, q.z, q.w}; }

JPH::ShapeRefC makeShape(const ColliderGeometry& collider)
{
    using Shape = ColliderComponent::Shape;
    if (collider.shape == Shape::Box)
    {
        const auto half = collider.size * 0.5f;
        const float bevel = std::min({JPH::cDefaultConvexRadius, half.x, half.y, half.z});
        return new JPH::BoxShape(toJolt(half), bevel);
    }
    if (collider.shape == Shape::Capsule && collider.halfCylinder > 0)
        return new JPH::CapsuleShape(collider.halfCylinder, collider.radius);
    return new JPH::SphereShape(collider.radius);
}
} // namespace

struct PhysicsWorld::Impl
{
    JPH::BroadPhaseLayerInterfaceTable layers{2, 2};
    JPH::ObjectLayerPairFilterTable pairs{2};
    std::optional<JPH::ObjectVsBroadPhaseLayerFilterTable> broadPhase;
    JPH::JobSystemSingleThreaded jobs{JPH::cMaxPhysicsJobs};
    JPH::TempAllocatorMalloc scratch;
    JPH::PhysicsSystem system;

    explicit Impl(uint32_t capacity)
    {
        layers.MapObjectToBroadPhaseLayer(fixedLayer, JPH::BroadPhaseLayer(0));
        layers.MapObjectToBroadPhaseLayer(movingLayer, JPH::BroadPhaseLayer(1));
        pairs.EnableCollision(movingLayer, fixedLayer);
        pairs.EnableCollision(movingLayer, movingLayer);
        broadPhase.emplace(layers, 2, pairs, 2);
        const auto contacts = std::max(1024u, capacity * 8);
        system.Init(capacity, 0, contacts * 2, contacts, layers, *broadPhase, pairs);
        // A small penetration allowance keeps errors from accumulating up a stack.
        auto settings = system.GetPhysicsSettings();
        settings.mPenetrationSlop = 0.003f;
        system.SetPhysicsSettings(settings);
        system.SetGravity({0, -9.81f, 0});
    }
};

PhysicsWorld::PhysicsWorld(uint32_t capacity)
{
    static JoltLibrary library;
    impl_ = std::make_unique<Impl>(std::max(64u, capacity));
}

PhysicsWorld::~PhysicsWorld() = default;

PhysicsWorld::Body PhysicsWorld::createBody(Entity entity, const RigidBodyComponent& settings,
                                            const ColliderGeometry& collider,
                                            const PhysicsMaterial& material)
{
    using Type = RigidBodyComponent::Type;
    const bool fixed = settings.type == Type::Static;
    const auto motion = fixed                            ? JPH::EMotionType::Static
                        : settings.type == Type::Dynamic ? JPH::EMotionType::Dynamic
                                                         : JPH::EMotionType::Kinematic;
    const auto shape = makeShape(collider);
    JPH::BodyCreationSettings body(shape, toJolt(collider.pose.position),
                                   toJolt(collider.pose.rotation), motion,
                                   fixed ? fixedLayer : movingLayer);
    body.mUserData = entity.id;
    body.mFriction = material.friction;
    body.mRestitution = material.restitution;
    if (settings.type == Type::Dynamic)
    {
        body.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        body.mMassPropertiesOverride.mMass = settings.mass;
    }
    const auto activation = fixed ? JPH::EActivation::DontActivate : JPH::EActivation::Activate;
    const auto id = impl_->system.GetBodyInterface().CreateAndAddBody(body, activation);
    if (id.IsInvalid())
        throw std::runtime_error("Jolt could not create a rigid body");
    return {id.GetIndexAndSequenceNumber(), settings.type};
}

void PhysicsWorld::removeBody(Body body)
{
    auto& bodies = impl_->system.GetBodyInterface();
    bodies.RemoveBody(JPH::BodyID(body.id));
    bodies.DestroyBody(JPH::BodyID(body.id));
}

void PhysicsWorld::setStaticPose(Body body, const BodyPose& pose)
{
    impl_->system.GetBodyInterface().SetPositionAndRotationWhenChanged(
        JPH::BodyID(body.id), toJolt(pose.position), toJolt(pose.rotation),
        JPH::EActivation::DontActivate);
}

void PhysicsWorld::moveKinematic(Body body, const BodyPose& pose, float dt)
{
    impl_->system.GetBodyInterface().MoveKinematic(JPH::BodyID(body.id), toJolt(pose.position),
                                                   toJolt(pose.rotation), dt);
}

BodyPose PhysicsWorld::pose(Body body) const
{
    JPH::RVec3 p;
    JPH::Quat q;
    impl_->system.GetBodyInterface().GetPositionAndRotation(JPH::BodyID(body.id), p, q);
    return {fromJolt(p), {q.GetW(), q.GetX(), q.GetY(), q.GetZ()}};
}

std::optional<RaycastHit> PhysicsWorld::raycast(const Ray& ray, float maxDistance) const
{
    const float length = glm::length(ray.direction);
    if (!(length > 0 && maxDistance > 0) || !std::isfinite(length) || !std::isfinite(maxDistance) ||
        glm::any(glm::isnan(ray.origin)) || glm::any(glm::isinf(ray.origin)))
        return {};

    // Jolt uses a finite displacement and returns a fraction of its length.
    const JPH::RRayCast segment(toJolt(ray.origin), toJolt(ray.direction / length * maxDistance));
    JPH::RayCastResult hit;
    if (!impl_->system.GetNarrowPhaseQuery().CastRay(segment, hit))
        return {};

    JPH::BodyLockRead lock(impl_->system.GetBodyLockInterface(), hit.mBodyID);
    if (!lock.Succeeded())
        return {};
    const auto& body = lock.GetBody();
    const auto position = segment.GetPointOnRay(hit.mFraction);
    const auto normal = hit.mFraction > 0
                            ? body.GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, position)
                            : JPH::Vec3::sZero();
    return RaycastHit{Entity{static_cast<uint32_t>(body.GetUserData())}, fromJolt(position),
                      fromJolt(normal), hit.mFraction * maxDistance};
}

void PhysicsWorld::addForce(Body body, glm::vec3 force)
{
    impl_->system.GetBodyInterface().AddForce(JPH::BodyID(body.id), toJolt(force));
}

void PhysicsWorld::addImpulse(Body body, glm::vec3 impulse, std::optional<glm::vec3> point)
{
    auto& bodies = impl_->system.GetBodyInterface();
    if (point)
        bodies.AddImpulse(JPH::BodyID(body.id), toJolt(impulse), toJolt(*point));
    else
        bodies.AddImpulse(JPH::BodyID(body.id), toJolt(impulse));
}

void PhysicsWorld::setLinearVelocity(Body body, glm::vec3 velocity)
{
    impl_->system.GetBodyInterface().SetLinearVelocity(JPH::BodyID(body.id), toJolt(velocity));
}

glm::vec3 PhysicsWorld::linearVelocity(Body body) const
{
    return fromJolt(impl_->system.GetBodyInterface().GetLinearVelocity(JPH::BodyID(body.id)));
}

glm::vec3 PhysicsWorld::angularVelocity(Body body) const
{
    return fromJolt(impl_->system.GetBodyInterface().GetAngularVelocity(JPH::BodyID(body.id)));
}

void PhysicsWorld::step(float dt)
{
    if (impl_->system.Update(dt, 1, &impl_->scratch, &impl_->jobs) !=
        JPH::EPhysicsUpdateError::None)
        throw std::runtime_error("Jolt contact or body pair capacity exceeded");
}
