#include "PhysicsWorld.h"
#include "JoltContactListener.h"
#include "JoltLayers.h"
#include "JoltMesh.h"

// Jolt requires its platform definitions before every other Jolt header.
#include <Jolt/Jolt.h>

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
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

JPH::Vec3 toJolt(glm::vec3 v) { return {v.x, v.y, v.z}; }
glm::vec3 fromJolt(JPH::Vec3 v) { return {v.GetX(), v.GetY(), v.GetZ()}; }
JPH::Quat toJolt(glm::quat q) { return {q.x, q.y, q.z, q.w}; }

JPH::RMat44 transform(const BodyPose& pose)
{
    return JPH::RMat44::sRotationTranslation(toJolt(pose.rotation), toJolt(pose.position));
}

glm::vec3 surfaceNormal(const JPH::CollideShapeResult& hit)
{
    return fromJolt(-hit.mPenetrationAxis.NormalizedOr(JPH::Vec3::sZero()));
}

// A floor touching the start capsule must not hide a wall farther along the sweep.
class BlockingHit final : public JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector>
{
  public:
    explicit BlockingHit(glm::vec3 direction) : direction_(direction) {}
    void AddHit(const JPH::ShapeCastResult& hit) override
    {
        if (glm::dot(direction_, surfaceNormal(hit)) < -1e-5f)
            ClosestHitCollisionCollector::AddHit(hit);
    }

  private:
    glm::vec3 direction_;
};

JPH::ShapeRefC makeShape(const ColliderGeometry& collider, const PhysicsMesh* mesh = nullptr)
{
    using Shape = ColliderComponent::Shape;
    if (collider.shape == Shape::Mesh)
    {
        if (!mesh)
            throw std::invalid_argument("Mesh colliders require a cooked static shape");
        if (collider.meshScale == glm::vec3(1))
            return mesh->shape;
        return new JPH::ScaledShape(mesh->shape, toJolt(collider.meshScale));
    }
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
    JoltLayers layers;
    JoltContactListener listener;
    JPH::JobSystemSingleThreaded jobs{JPH::cMaxPhysicsJobs};
    JPH::TempAllocatorMalloc scratch;
    JPH::PhysicsSystem system;

    explicit Impl(uint32_t capacity)
    {
        const auto contacts = std::max(1024u, capacity * 8);
        system.Init(capacity, 0, contacts * 2, contacts, layers, layers, layers);
        system.SetContactListener(&listener);
        // A small penetration allowance keeps errors from accumulating up a stack.
        auto settings = system.GetPhysicsSettings();
        settings.mPenetrationSlop = 0.003f;
        system.SetPhysicsSettings(settings);
        system.SetGravity({0, -gravity, 0});
    }
};

void initializeJolt() { static JoltLibrary library; }

PhysicsWorld::PhysicsWorld(uint32_t capacity)
{
    initializeJolt();
    impl_ = std::make_unique<Impl>(std::max(64u, capacity));
}

PhysicsWorld::~PhysicsWorld() = default;

PhysicsWorld::Body PhysicsWorld::createBody(Entity entity, const RigidBodyComponent& settings,
                                            const ColliderGeometry& collider,
                                            const ColliderComponent& component,
                                            const PhysicsMesh* mesh)
{
    using Type = RigidBodyComponent::Type;
    if (collider.shape == ColliderComponent::Shape::Mesh &&
        (component.isTrigger || settings.type != Type::Static))
        throw std::invalid_argument("Mesh colliders require a solid static body");
    if (component.isTrigger && settings.type == Type::Dynamic)
        throw std::invalid_argument("Dynamic body cannot be a trigger");
    // Active kinematic sensors also detect sleeping bodies and static geometry.
    const bool fixed = !component.isTrigger && settings.type == Type::Static;
    const auto motion = fixed                            ? JPH::EMotionType::Static
                        : settings.type == Type::Dynamic ? JPH::EMotionType::Dynamic
                                                         : JPH::EMotionType::Kinematic;
    const auto shape = makeShape(collider, mesh);
    JPH::BodyCreationSettings body(
        shape, toJolt(collider.pose.position), toJolt(collider.pose.rotation), motion,
        impl_->layers.intern(component.filter, fixed, component.isTrigger));
    body.mIsSensor = component.isTrigger;
    body.mCollideKinematicVsNonDynamic = component.isTrigger;
    body.mUserData = entity.id;
    body.mFriction = component.material.friction;
    body.mRestitution = component.material.restitution;
    if (settings.type == Type::Dynamic)
    {
        if (settings.continuousCollision)
            body.mMotionQuality = JPH::EMotionQuality::LinearCast;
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

std::optional<RaycastHit> PhysicsWorld::raycast(const Ray& ray, float maxDistance,
                                                const PhysicsQueryFilter& filter) const
{
    const float length = glm::length(ray.direction);
    if (!(length > 0 && maxDistance > 0) || !std::isfinite(length) || !std::isfinite(maxDistance) ||
        glm::any(glm::isnan(ray.origin)) || glm::any(glm::isinf(ray.origin)))
        return {};

    // Jolt uses a finite displacement and returns a fraction of its length.
    const JPH::RRayCast segment(toJolt(ray.origin), toJolt(ray.direction / length * maxDistance));
    JPH::RayCastResult hit;
    const JoltQueryFilter rayFilter(impl_->layers, filter);
    if (!impl_->system.GetNarrowPhaseQuery().CastRay(segment, hit, {}, {}, rayFilter))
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

std::optional<ShapeCastHit> PhysicsWorld::shapeCast(const ColliderGeometry& shape,
                                                    glm::vec3 displacement,
                                                    const PhysicsQueryFilter& filter) const
{
    const float length = glm::length(displacement);
    if (!(length > 0) || !std::isfinite(length))
        return {};
    const auto convex = makeShape(shape);
    const JPH::RShapeCast cast(convex, JPH::Vec3::sReplicate(1), transform(shape.pose),
                               toJolt(displacement));
    JPH::ShapeCastSettings settings;
    settings.mUseShrunkenShapeAndConvexRadius = true;
    settings.mReturnDeepestPoint = true;
    // Let Jolt reject internal edges that would snag a capsule crossing coplanar faces.
    settings.mActiveEdgeMovementDirection = toJolt(displacement);
    BlockingHit collector(displacement / length);
    impl_->system.GetNarrowPhaseQuery().CastShape(cast, settings, JPH::RVec3::sZero(), collector,
                                                  {}, {}, JoltQueryFilter(impl_->layers, filter));
    if (!collector.HadHit())
        return {};
    const auto& hit = collector.mHit;
    const auto id = impl_->system.GetBodyInterface().GetUserData(hit.mBodyID2);
    return ShapeCastHit{Entity{uint32_t(id)}, fromJolt(hit.mContactPointOn2), surfaceNormal(hit),
                        hit.mFraction, length * hit.mFraction};
}

std::vector<OverlapHit> PhysicsWorld::overlap(const ColliderGeometry& shape,
                                              const PhysicsQueryFilter& filter) const
{
    JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
    impl_->system.GetNarrowPhaseQuery().CollideShape(
        makeShape(shape), JPH::Vec3::sReplicate(1), transform(shape.pose), {}, JPH::RVec3::sZero(),
        collector, {}, {}, JoltQueryFilter(impl_->layers, filter));

    std::vector<OverlapHit> result;
    for (const auto& hit : collector.mHits)
    {
        if (hit.mPenetrationDepth <= 0)
            continue;
        const auto id = impl_->system.GetBodyInterface().GetUserData(hit.mBodyID2);
        result.push_back({Entity{uint32_t(id)}, surfaceNormal(hit), hit.mPenetrationDepth});
    }
    return result;
}

std::vector<glm::vec3> PhysicsWorld::nearbyTriangles(Body body, glm::vec3 center,
                                                     float radius) const
{
    // Query the cooked BVH, never scan the full render mesh for a debug overlay.
    constexpr int limit = 256;
    const auto shape = impl_->system.GetBodyInterface().GetTransformedShape(JPH::BodyID(body.id));
    const JPH::AABox area(toJolt(center - radius), toJolt(center + radius));
    // ScaledShape is a decorator. Only the leaf supports triangle enumeration.
    JPH::AllHitCollisionCollector<JPH::TransformedShapeCollector> leaves;
    shape.CollectTransformedShapes(area, leaves);
    std::vector<glm::vec3> result;
    for (const auto& leaf : leaves.mHits)
    {
        JPH::TransformedShape::GetTrianglesContext context;
        leaf.GetTrianglesStart(context, area, JPH::RVec3::sZero());
        JPH::Float3 vertices[3 * limit];
        const int count = leaf.GetTrianglesNext(context, limit, vertices);
        // BVH leaves can extend outside the requested area.
        for (int i = 0; i < 3 * count; i += 3)
        {
            const JPH::Vec3 a(vertices[i]), b(vertices[i + 1]), c(vertices[i + 2]);
            JPH::AABox bounds;
            bounds.Encapsulate(a);
            bounds.Encapsulate(b);
            bounds.Encapsulate(c);
            if (area.Overlaps(bounds))
                result.insert(result.end(), {fromJolt(a), fromJolt(b), fromJolt(c)});
        }
    }
    return result;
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

glm::vec3 PhysicsWorld::pointVelocity(Body body, glm::vec3 point) const
{
    return fromJolt(
        impl_->system.GetBodyInterface().GetPointVelocity(JPH::BodyID(body.id), toJolt(point)));
}

void PhysicsWorld::step(float dt, std::vector<PhysicsEvent>& events)
{
    if (impl_->system.Update(dt, 1, &impl_->scratch, &impl_->jobs) !=
        JPH::EPhysicsUpdateError::None)
        throw std::runtime_error("Jolt contact or body pair capacity exceeded");
    impl_->listener.flush(impl_->system.GetBodyLockInterfaceNoLock(), events);
}
