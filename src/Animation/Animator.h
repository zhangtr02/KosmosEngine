#pragma once

#include "ModelPose.h"
#include <memory>

class Animator
{
  public:
    explicit Animator(std::shared_ptr<const ModelScene> model);
    const auto& clips() const { return model_->clips; }
    const ModelPose* pose() const { return pose_.world.empty() ? nullptr : &pose_; }
    size_t clipIndex() const { return clipIndex_; }
    float time() const { return time_; }
    bool isPlaying() const { return playing_; }
    void play(size_t index);
    void setPlaying(bool enabled);
    void seek(float time);
    void reset();
    void update(float deltaTime);

  private:
    std::shared_ptr<const ModelScene> model_;
    ModelPose pose_;
    size_t clipIndex_ = 0;
    float time_ = 0.0f;
    bool playing_ = false;
};
