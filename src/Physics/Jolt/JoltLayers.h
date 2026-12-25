#pragma once

#include "Physics/PhysicsQuery.h"
#include "Core/Physics/CollisionFilter.h"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <algorithm>
#include <stdexcept>
#include <vector>

// Jolt object layers are small indices. Share one index per authored configuration,
// keeping the full 32-bit masks independent of the two broad-phase trees.
class JoltLayers final : public JPH::BroadPhaseLayerInterface,
                         public JPH::ObjectVsBroadPhaseLayerFilter,
                         public JPH::ObjectLayerPairFilter
{
    struct Layer
    {
        CollisionFilter filter;
        bool fixed;
        bool trigger;
        bool operator==(const Layer&) const = default;
    };
    std::vector<Layer> layers_;

  public:
    JPH::ObjectLayer intern(CollisionFilter filter, bool fixed, bool trigger)
    {
        const Layer layer{filter, fixed, trigger};
        const auto found = std::ranges::find(layers_, layer);
        if (found != layers_.end())
            return static_cast<JPH::ObjectLayer>(found - layers_.begin());
        if (layers_.size() >= JPH::cObjectLayerInvalid)
            throw std::runtime_error("Too many collision layer combinations");
        layers_.push_back(layer);
        return static_cast<JPH::ObjectLayer>(layers_.size() - 1);
    }

    JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override
    {
        return JPH::BroadPhaseLayer(layers_[layer].fixed ? 0 : 1);
    }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override
    {
        return layer == JPH::BroadPhaseLayer(0) ? "Fixed" : "Moving";
    }
#endif

    bool ShouldCollide(JPH::ObjectLayer a, JPH::BroadPhaseLayer b) const override
    {
        return !layers_[a].fixed || b != JPH::BroadPhaseLayer(0);
    }

    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override
    {
        const auto& x = layers_[a];
        const auto& y = layers_[b];
        // Only a trigger's own mask determines which bodies it monitors.
        if (x.trigger)
            return !y.trigger && x.filter.detects(y.filter);
        if (y.trigger)
            return y.filter.detects(x.filter);
        return !(x.fixed && y.fixed) && (x.filter.detects(y.filter) || y.filter.detects(x.filter));
    }

    uint32_t bits(JPH::ObjectLayer layer) const { return layers_[layer].filter.layer; }
};

class JoltQueryFilter final : public JPH::BodyFilter
{
  public:
    JoltQueryFilter(const JoltLayers& layers, const PhysicsQueryFilter& filter)
        : layers_(layers), filter_(filter)
    {
    }

    bool ShouldCollideLocked(const JPH::Body& body) const override
    {
        return (filter_.includeTriggers || !body.IsSensor()) &&
               body.GetUserData() != filter_.exclude.id &&
               body.GetUserData() != filter_.excludeAlso.id &&
               (filter_.mask & layers_.bits(body.GetObjectLayer())) != 0;
    }

  private:
    const JoltLayers& layers_;
    PhysicsQueryFilter filter_;
};
