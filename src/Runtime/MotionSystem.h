#pragma once

#include "Math/Transform.h"
#include "Scene/ComponentMap.h"

class Scene;

class MotionSystem
{
  public:
    static bool isActive(const Scene& scene, Entity entity);
    void update(Scene& scene, double time);

  private:
    ComponentMap<Transform> origins_;
};
