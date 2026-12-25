#pragma once

#include <cstdint>
#include <glm/vec4.hpp>
#include <string>
#include <vector>

enum class AnimationTarget
{
    Translation,
    Rotation,
    Scale,
    Weights,
    Visibility,
    BaseColor,
    TextureOffset,
    TextureScale,
    TextureRotation
};

struct AnimationBinding
{
    AnimationTarget target;
    uint32_t index;
    uint32_t element = 0; // Animated texture slot.
};

enum class AnimationInterpolation
{
    Linear,
    Step,
    CubicSpline
};

struct AnimationTrack
{
    AnimationBinding binding;
    AnimationInterpolation interpolation;
    std::vector<float> times;
    std::vector<glm::vec4> values;
    std::vector<float> weightValues;
};

struct AnimationClip
{
    std::string name;
    float duration = 0.0f;
    std::vector<AnimationTrack> tracks;
};
