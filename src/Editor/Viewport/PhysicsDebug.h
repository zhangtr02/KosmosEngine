#pragma once

#include "Physics/PhysicsQuery.h"
#include <optional>
#include <vector>

class PhysicsSystem;

// Editor-only ray tests. Pending clicks are consumed at the next physics step.
class PhysicsDebug
{
  public:
    struct Trace
    {
        Ray ray;
        std::optional<RaycastHit> hit;
        glm::vec3 impulse{};
    };

    bool enabled = false;
    static constexpr float range = 100.0f;
    void queuePush(const Ray& ray) { pending_.push_back(ray); }
    void cancel() { pending_.clear(); }
    void reset()
    {
        cancel();
        last_.reset();
    }
    void applyPending(PhysicsSystem& physics, Entity exclude = {});
    const std::optional<Trace>& lastTrace() const { return last_; }

  private:
    std::vector<Ray> pending_;
    std::optional<Trace> last_;
};
