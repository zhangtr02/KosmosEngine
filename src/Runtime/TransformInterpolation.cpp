#include "TransformInterpolation.h"
#include "Scene/Scene.h"

void TransformInterpolation::capture(const Scene& scene)
{
    const auto& transforms = scene.transforms();
    if (camera_ != scene.mainCamera())
    {
        samples_.clear();
        camera_ = scene.mainCamera();
    }
    movingParents_.clear();
    for (auto& [entity, sample] : samples_)
        sample.visited = sample.active = false;

    const auto activate = [&](Entity entity, Sample& sample)
    {
        if (sample.active)
            return;
        sample.active = true;
        if (!transforms.children(entity).empty())
            movingParents_.push_back(entity);
    };

    // Share a single pair of samples when several bodies have the same parent.
    const auto record = [&](Entity entity)
    {
        while (entity)
        {
            auto [it, inserted] = samples_.try_emplace(entity);
            auto& sample = it->second;
            if (sample.visited)
                break;

            const auto parent = transforms.parent(entity);
            const auto& local = transforms.local(entity);
            sample.previous = inserted || sample.parent != parent ? local : sample.current;
            sample.current = local;
            sample.parent = parent;
            sample.visited = true;
            if (sample.moved())
                activate(entity, sample);
            entity = parent;
        }
    };
    for (const auto& [entity, body] : scene.components<RigidBodyComponent>())
    {
        if (body.type != RigidBodyComponent::Type::Static &&
            scene.tryGet<ColliderComponent>(entity)->enabled)
            record(entity);
    }
    for (const auto& [entity, motion] : scene.components<MotionComponent>())
        if (motion.enabled && !scene.tryGet<ColliderComponent>(entity))
            record(entity);
    record(camera_);

    // Propagate motion once per tick. Unrelated static hierarchies keep their cached worlds.
    for (size_t i = 0; i < movingParents_.size(); ++i)
    {
        for (const auto child : transforms.children(movingParents_[i]))
        {
            record(child);
            activate(child, samples_.at(child));
        }
    }
    std::erase_if(samples_,
                  [](const auto& pair)
                  {
                      return !pair.second.visited;
                  });
}

RenderTransforms TransformInterpolation::sample(const Scene& scene, float alpha) const
{
    if (alpha >= 1 || samples_.empty() || camera_ != scene.mainCamera())
        return {scene.transforms()};
    return {scene.transforms(), this, alpha};
}

glm::mat4 RenderTransforms::world(Entity entity) const
{
    if (!history)
        return transforms.world(entity);

    // Walk only the moving part of the chain. Children inherit their parent's
    // interpolated motion even if their own local transform never changed.
    const Entity leaf = entity;
    glm::mat4 result(1.0f);
    while (entity)
    {
        const auto it = history->samples_.find(entity);
        if (it == history->samples_.end() || !it->second.active)
            return entity == leaf ? transforms.world(entity) : transforms.world(entity) * result;

        const auto& sample = it->second;
        const auto parent = transforms.parent(entity);
        const auto& a = sample.previous;
        const auto& b = sample.current;
        if (parent != sample.parent || b != transforms.local(entity))
            return transforms.world(entity) * result;

        if (!sample.moved())
            result = transforms.localMatrix(entity) * result;
        else
        {
            // Keep current scale and shear. Decomposing a rotating rigid body can
            // introduce tiny changes in both, even with an unchanged collider.
            auto local = b;
            local.position = glm::mix(a.position, b.position, alpha);
            const auto rotation = glm::slerp(glm::quat(glm::radians(a.rotation)),
                                             glm::quat(glm::radians(b.rotation)), alpha);
            result = local.matrix(rotation) * result;
        }
        entity = parent;
    }
    return result;
}
