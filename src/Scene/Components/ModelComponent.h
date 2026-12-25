#pragma once

#include "Animation/Animator.h"
#include "Assets/Model/ModelHandle.h"
#include <stdexcept>
#include <utility>

class ModelComponent
{
  public:
    explicit ModelComponent(ModelHandle model) : model_(std::move(model))
    {
        if (!model_.scene)
            throw std::invalid_argument("Invalid model component");
        if (!model_.scene->clips.empty())
            animator_ = std::make_unique<Animator>(model_.scene);
    }
    // Instances share the immutable model but own their playback state and evaluated pose.
    ModelComponent(const ModelComponent& other)
        : materialVariant(other.materialVariant), model_(other.model_),
          animator_(other.animator_ ? std::make_unique<Animator>(*other.animator_) : nullptr)
    {
    }
    ModelComponent(ModelComponent&&) = default;
    ModelComponent& operator=(ModelComponent&&) = default;

    uint32_t materialVariant = defaultMaterialVariant;
    const ModelHandle& asset() const { return model_; }
    Animator* animator() { return animator_.get(); }
    const Animator* animator() const { return animator_.get(); }
    const ModelPose* pose() const { return animator_ ? animator_->pose() : nullptr; }
    const Aabb& bounds() const { return pose() ? pose()->bounds : model_.bounds; }

  private:
    ModelHandle model_;
    std::unique_ptr<Animator> animator_;
};
