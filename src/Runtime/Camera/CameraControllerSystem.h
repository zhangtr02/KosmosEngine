#pragma once

#include "FreeFlightController.h"
#include "Scene/Entity.h"

class Scene;

class CameraControllerSystem
{
  public:
    void update(Scene& scene, const Input& input, float deltaTime);

  private:
    Entity active_;
    FreeFlightController flight_;
};
