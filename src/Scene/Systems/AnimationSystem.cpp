#include "AnimationSystem.h"
#include "Core/JobSystem.h"
#include "Scene/Components/ModelComponent.h"
#include <vector>

void AnimationSystem::update(ComponentMap<ModelComponent>& models, float deltaTime, JobSystem& jobs)
{
    // Model instances own their poses. Keep node evaluation within a pose parent-first.
    constexpr size_t threshold = 16;
    std::vector<Animator*> playing;
    for (auto& [entity, model] : models)
        if (auto* animator = model.animator(); animator && animator->isPlaying())
            playing.push_back(animator);

    const auto updateRange = [&](size_t begin, size_t end)
    {
        for (size_t i = begin; i < end; ++i)
            playing[i]->update(deltaTime);
    };
    if (playing.size() < threshold)
        updateRange(0, playing.size());
    else
        jobs.parallelFor(playing.size(), 4, updateRange);
}
