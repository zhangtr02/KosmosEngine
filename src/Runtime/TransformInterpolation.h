#pragma once

#include "Math/Transform.h"
#include "Scene/Entity.h"

#include <map>
#include <vector>

class Scene;
class TransformSystem;

// A read-only view for a single frame. Simulation always reads TransformSystem directly.
class TransformInterpolation;
struct RenderTransforms
{
    const TransformSystem& transforms;
    const TransformInterpolation* history = nullptr;
    float alpha = 1;
    glm::mat4 world(Entity entity) const;
};

class TransformInterpolation
{
  public:
    void capture(const Scene& scene);
    RenderTransforms sample(const Scene& scene, float alpha) const;

  private:
    friend struct RenderTransforms;
    struct Sample
    {
        Entity parent;
        Transform previous, current;
        bool visited = false;
        bool active = false; // Local motion or motion inherited from an ancestor.
        bool moved() const
        {
            return previous.position != current.position || previous.rotation != current.rotation;
        }
    };

    std::map<Entity, Sample> samples_;
    std::vector<Entity> movingParents_;
    Entity camera_;
};
