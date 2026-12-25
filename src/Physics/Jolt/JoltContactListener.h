#pragma once

#include "Physics/PhysicsEvent.h"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/BodyLockInterface.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <map>
#include <mutex>
#include <vector>

// Jolt orders the bodies by ID. Aggregate subshape contacts into one logical pair.
// Callbacks only record changes; the scene is never accessed from a physics job.
class JoltContactListener final : public JPH::ContactListener
{
    using Pair = std::pair<JPH::BodyID, JPH::BodyID>;
    struct Contact
    {
        Entity first, second;
        bool trigger;
        unsigned count = 0;
        bool reported = false;
    };
    std::map<Pair, Contact> contacts_;
    std::mutex mutex_;

  public:
    void OnContactAdded(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold&,
                        JPH::ContactSettings&) override
    {
        Entity first{static_cast<uint32_t>(a.GetUserData())};
        Entity second{static_cast<uint32_t>(b.GetUserData())};
        if (b.IsSensor())
            std::swap(first, second);
        std::lock_guard lock(mutex_);
        auto [it, inserted] = contacts_.try_emplace(
            Pair{a.GetID(), b.GetID()}, Contact{first, second, a.IsSensor() || b.IsSensor()});
        ++it->second.count;
    }

    void OnContactRemoved(const JPH::SubShapeIDPair& pair) override
    {
        // Either body may already have been destroyed. Only the IDs are safe to use.
        std::lock_guard lock(mutex_);
        const auto it = contacts_.find({pair.GetBody1ID(), pair.GetBody2ID()});
        if (it != contacts_.end() && it->second.count)
            --it->second.count;
    }

    // Called on the simulation thread after Update has joined all jobs.
    void flush(const JPH::BodyLockInterface& bodies, std::vector<PhysicsEvent>& events)
    {
        using Type = PhysicsEventType;
        for (auto it = contacts_.begin(); it != contacts_.end();)
        {
            auto& [pair, contact] = *it;
            if (contact.count)
            {
                if (!contact.reported)
                    events.push_back({contact.trigger ? Type::TriggerEnter : Type::CollisionEnter,
                                      contact.first, contact.second});
                contact.reported = true;
                ++it;
                continue;
            }

            // Jolt drops contacts when an island sleeps. Keep the pair until it
            // wakes up or one body disappears. Active sensors never sleep.
            const auto* a = bodies.TryGetBody(pair.first);
            const auto* b = bodies.TryGetBody(pair.second);
            if (a && b && !a->IsActive() && !b->IsActive())
            {
                ++it;
                continue;
            }
            if (contact.reported)
                events.push_back({contact.trigger ? Type::TriggerExit : Type::CollisionExit,
                                  contact.first, contact.second});
            it = contacts_.erase(it);
        }
    }
};
