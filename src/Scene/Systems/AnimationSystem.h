#pragma once

#include "Scene/ComponentMap.h"

class ModelComponent;

namespace AnimationSystem
{
void update(ComponentMap<ModelComponent>& models, float deltaTime);
}
