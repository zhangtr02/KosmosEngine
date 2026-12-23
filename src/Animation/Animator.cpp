#include "Animator.h"
#include "AnimationSampler.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

Animator::Animator(std::shared_ptr<const ModelScene> model) : model_(std::move(model))
{
    if (!model_ || model_->clips.empty())
        throw std::invalid_argument("Animator needs animation clips");
    const auto& clips = model_->clips;
    for (size_t i = 0; i < clips.size(); ++i)
        if (clips[i].duration > 0.0f)
        {
            play(i);
            break;
        }
}

void Animator::play(size_t index)
{
    const auto& animation = model_->clips.at(index);
    clipIndex_ = index;
    time_ = 0.0f;
    playing_ = animation.duration > 0.0f;
    evaluatePose(*model_, animation, time_, pose_);
}

void Animator::setPlaying(bool enabled)
{
    if (!enabled)
    {
        playing_ = false;
        return;
    }
    if (!pose() || time_ >= model_->clips[clipIndex_].duration)
        play(clipIndex_);
    else
        playing_ = true;
}

void Animator::seek(float time)
{
    const auto& animation = model_->clips.at(clipIndex_);
    playing_ = false;
    time_ = std::clamp(time, 0.0f, animation.duration);
    evaluatePose(*model_, animation, time_, pose_);
}

void Animator::reset()
{
    playing_ = false;
    time_ = 0.0f;
    pose_.world.clear();
}

void Animator::update(float deltaTime)
{
    if (!playing_)
        return;
    const auto& clip = model_->clips[clipIndex_];
    time_ = std::fmod(time_ + deltaTime, clip.duration);
    evaluatePose(*model_, clip, time_, pose_);
}
