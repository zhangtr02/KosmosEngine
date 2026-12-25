#pragma once

#include "Core/Entity.h"
#include "FreeFlightController.h"

class Scene;

class CameraControllerSystem
{
  public:
    void update(Scene& scene, const Input& input, float deltaTime);

  private:
    Entity active_;
    FreeFlightController flight_;
};
