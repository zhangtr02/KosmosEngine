#pragma once

#include "CharacterController.h"
#include "Scene/ComponentMap.h"

class Scene;
class Input;

class CharacterSystem
{
  public:
    static Entity controlledCharacter(const Scene& scene);
    void releaseInput();
    void update(Scene& scene, PhysicsSystem& physics, const Input* input, float dt);
    const CharacterState* state(Entity entity) const { return states_.tryGet(entity); }

  private:
    ComponentMap<CharacterState> states_;
};
