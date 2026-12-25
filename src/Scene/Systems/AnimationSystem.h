#pragma once

#include "Scene/ComponentMap.h"

class ModelComponent;
class JobSystem;

namespace AnimationSystem
{
void update(ComponentMap<ModelComponent>& models, float deltaTime, JobSystem& jobs);
}
