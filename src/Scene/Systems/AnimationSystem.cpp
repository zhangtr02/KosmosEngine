#include "AnimationSystem.h"
#include "Scene/Components/ModelComponent.h"

void AnimationSystem::update(ComponentMap<ModelComponent>& models, float deltaTime)
{
    for (auto& [entity, model] : models)
        if (auto* animator = model.animator())
            animator->update(deltaTime);
}
