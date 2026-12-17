#pragma once

#include "Material.h"
#include "Math/Aabb.h"
#include <cstdint>
#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <optional>
#include <string>
#include <vector>

struct NodeTransform
{
    glm::vec3 translation{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f};

    glm::mat4 matrix() const;
};

inline constexpr uint32_t noParentNode = UINT32_MAX;
inline constexpr uint32_t defaultMaterialVariant = UINT32_MAX;

struct SceneNode
{
    uint32_t parent = noParentNode;
    NodeTransform transform;
    std::optional<glm::mat4> matrix;
    std::optional<Aabb> meshBounds;
    bool visible = true;
    uint32_t morphOffset{};
    std::vector<Aabb> morphBounds;
};

enum class PunctualLightType
{
    Point,
    Spot,
    Directional
};

struct PunctualLight
{
    uint32_t node;
    PunctualLightType type;
    glm::vec3 color;
    float intensity;
    float range; // Zero means unlimited.
    glm::vec2 coneCosines;
    glm::vec3 localDirection{0.0f, 0.0f, -1.0f};
    float distanceDecay = 2.0f; // Exponent of the inverse-distance attenuation.
    bool castsShadows = true;
    float intensityScale = 1.0f; // Converts the authored value to lux or candela.
};

struct SkinJoint
{
    uint32_t node;
    glm::mat4 inverseBind{1.0f};
    std::optional<Aabb> meshBounds;
    uint32_t morphNode = noParentNode;
};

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

struct ModelScene
{
    std::vector<std::string> materialVariants;
    std::vector<SceneNode> nodes; // Parents precede their children.
    std::vector<glm::mat4> restWorld;
    std::vector<uint8_t> restVisibility;
    std::vector<PunctualLight> lights;
    std::vector<AnimationClip> clips;
    std::vector<SkinJoint> joints;
    std::vector<glm::mat4> restJoints;
    std::vector<float> restWeights;
    std::vector<MaterialValues> restMaterials;
    uint32_t gpuMaterialCount = 0;
};

struct ModelPose
{
    std::vector<NodeTransform> local;
    std::vector<glm::mat4> world;
    std::vector<uint8_t> visibility;
    std::vector<glm::mat4> joints;
    std::vector<float> morphWeights;
    std::vector<MaterialValues> materials;
    Aabb bounds{};
    uint64_t revision = 0; // Changes on evaluation, stays constant while paused.
};

void evaluatePose(const ModelScene& scene, const AnimationClip& clip, float time, ModelPose& pose);
