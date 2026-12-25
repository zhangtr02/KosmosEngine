#include "CgltfAdapter.h"
#include "GltfData.h"
#include "GltfImporter.h"

#include <algorithm>
#include <cmath>

using gltf::readAccessor;

namespace
{
std::optional<AnimationBinding> animationBinding(std::string_view path)
{
    using enum AnimationTarget;
    const bool node = path.starts_with("/nodes/");
    if (!node && !path.starts_with("/materials/"))
        return std::nullopt;
    path.remove_prefix(node ? 7 : 11);
    const auto slash = path.find('/');
    if (slash == path.npos)
        return std::nullopt;
    const auto index = gltf::pointerIndex(path.substr(0, slash));
    if (!index)
        return std::nullopt;
    path.remove_prefix(slash + 1);
    if (node)
    {
        if (path == "extensions/KHR_node_visibility/visible")
            return AnimationBinding{Visibility, *index};
        return std::nullopt;
    }
    if (path == "pbrMetallicRoughness/baseColorFactor")
        return AnimationBinding{BaseColor, *index};
    constexpr std::string_view transform = "/extensions/KHR_texture_transform/";
    const auto extension = path.find(transform);
    if (extension == path.npos)
        return std::nullopt;
    constexpr std::string_view slots[]{
        "pbrMetallicRoughness/baseColorTexture",
        "normalTexture",
        "pbrMetallicRoughness/metallicRoughnessTexture",
        "occlusionTexture",
        "emissiveTexture",
        "extensions/KHR_materials_specular/specularTexture",
        "extensions/KHR_materials_specular/specularColorTexture",
        "extensions/KHR_materials_clearcoat/clearcoatTexture",
        "extensions/KHR_materials_clearcoat/clearcoatRoughnessTexture",
        "extensions/KHR_materials_clearcoat/clearcoatNormalTexture",
        "extensions/KHR_materials_sheen/sheenColorTexture",
        "extensions/KHR_materials_sheen/sheenRoughnessTexture",
        "extensions/KHR_materials_anisotropy/anisotropyTexture",
        "extensions/KHR_materials_iridescence/iridescenceTexture",
        "extensions/KHR_materials_iridescence/iridescenceThicknessTexture",
        "extensions/KHR_materials_transmission/transmissionTexture",
        "extensions/KHR_materials_volume/thicknessTexture",
        "extensions/KHR_materials_diffuse_transmission/diffuseTransmissionTexture",
        "extensions/KHR_materials_diffuse_transmission/diffuseTransmissionColorTexture"};
    static_assert(std::size(slots) == RetroreflectionSlot);
    for (uint32_t slot = 0; slot < std::size(slots); ++slot)
        if (path.substr(0, extension) == slots[slot])
        {
            const auto property = path.substr(extension + transform.size());
            if (property == "offset")
                return AnimationBinding{TextureOffset, *index, slot};
            if (property == "scale")
                return AnimationBinding{TextureScale, *index, slot};
            if (property == "rotation")
                return AnimationBinding{TextureRotation, *index, slot};
        }
    return std::nullopt;
}

bool readAnimationTrack(const cgltf_animation_sampler& sampler, AnimationTrack& track,
                        size_t morphCount)
{
    using enum AnimationTarget;
    const auto& input = *sampler.input;
    const auto& output = *sampler.output;
    const auto target = track.binding.target;
    const bool rotation = target == Rotation;
    const bool weights = target == Weights;
    switch (sampler.interpolation)
    {
    case cgltf_interpolation_type_linear:
        track.interpolation = AnimationInterpolation::Linear;
        break;
    case cgltf_interpolation_type_step:
        track.interpolation = AnimationInterpolation::Step;
        break;
    case cgltf_interpolation_type_cubic_spline:
        track.interpolation = AnimationInterpolation::CubicSpline;
        break;
    default:
        return false;
    }
    const bool cubic = track.interpolation == AnimationInterpolation::CubicSpline;
    const size_t stride = cubic ? 3 : 1;
    const auto component = output.component_type;
    const bool normalized =
        output.normalized &&
        ((rotation &&
          (component == cgltf_component_type_r_8 || component == cgltf_component_type_r_16)) ||
         (weights &&
          (component == cgltf_component_type_r_8 || component == cgltf_component_type_r_8u ||
           component == cgltf_component_type_r_16 || component == cgltf_component_type_r_16u)));
    const bool componentValid = target == Visibility
                                    ? component == cgltf_component_type_r_8u &&
                                          track.interpolation == AnimationInterpolation::Step
                                    : component == cgltf_component_type_r_32f || normalized;
    auto type = cgltf_type_scalar;
    if (rotation || target == BaseColor)
        type = cgltf_type_vec4;
    else if (target == Translation || target == Scale)
        type = cgltf_type_vec3;
    else if (target == TextureOffset || target == TextureScale)
        type = cgltf_type_vec2;
    const size_t valuesPerKey = weights ? morphCount : 1;
    if (input.type != cgltf_type_scalar || input.component_type != cgltf_component_type_r_32f ||
        input.count < (cubic ? 2u : 1u) || output.type != type || !componentValid ||
        !valuesPerKey || output.count % stride || output.count / stride % valuesPerKey ||
        output.count / stride / valuesPerKey != input.count)
        return false;

    track.times.resize(input.count);
    if (!readAccessor(input, input.count,
                      [&](size_t i)
                      {
                          return &track.times[i];
                      }))
        return false;
    float previous = -1.0f;
    for (float time : track.times)
    {
        if (!std::isfinite(time) || time < 0.0f || time <= previous)
            return false;
        previous = time;
    }
    if (weights)
    {
        track.weightValues.resize(output.count);
        if (!readAccessor(output, output.count,
                          [&](size_t i)
                          {
                              return &track.weightValues[i];
                          }))
            return false;
        return std::ranges::all_of(track.weightValues,
                                   [](float value)
                                   {
                                       return std::isfinite(value);
                                   });
    }
    track.values.resize(output.count, glm::vec4(0.0f));
    if (!readAccessor(output, output.count,
                      [&](size_t i)
                      {
                          return glm::value_ptr(track.values[i]);
                      }))
        return false;
    for (size_t i = 0; i < track.values.size(); ++i)
    {
        auto& value = track.values[i];
        for (glm::length_t c = 0; c < static_cast<glm::length_t>(cgltf_num_components(type)); ++c)
            if (!std::isfinite(value[c]))
                return false;
        if (rotation && (!cubic || i % 3 == 1))
        {
            const float length = glm::length(value);
            if (!std::isfinite(length) || length == 0.0f)
                return false;
            value /= length;
        }
    }
    return true;
}
} // namespace

void GltfImporter::readAnimationBindings()
{
    animatedUvSlots.resize(data->materials_count);
    for (const auto& animation : std::span(data->animations, data->animations_count))
        for (const auto& channel : std::span(animation.channels, animation.channels_count))
        {
            const auto* extension = gltf::findExtension(
                {channel.extensions, channel.extensions_count}, "KHR_animation_pointer");
            if (!extension)
                continue;
            const auto token = gltfJsonProperty(extension->data, "pointer");
            require(!channel.target_node &&
                        channel.target_path == cgltf_animation_path_type_invalid && token &&
                        token->isString,
                    "invalid KHR_animation_pointer target");
            std::string pointer(token->text);
            pointer.resize(cgltf_decode_string(pointer.data()));
            const auto binding = animationBinding(pointer);
            if (!binding)
            {
                if (pointerRequired)
                    throw std::runtime_error("Unsupported glTF animation pointer: " + pointer);
                continue;
            }
            const bool material = binding->target >= AnimationTarget::BaseColor;
            require(binding->index < (material ? data->materials_count : data->nodes_count),
                    "animation pointer index out of range");
            pointerTargets.emplace(&channel, *binding);
            if (binding->target >= AnimationTarget::TextureOffset)
                animatedUvSlots[binding->index] |= 1u << binding->element;
        }
}

void GltfImporter::readAnimations()
{
    for (size_t i = 0; i < data->animations_count; ++i)
    {
        const auto& animation = data->animations[i];
        AnimationClip clip;
        clip.name = animation.name && animation.name[0] ? animation.name
                                                        : "Animation " + std::to_string(i + 1);
        for (size_t c = 0; c < animation.channels_count; ++c)
        {
            if (progress)
                progress(ImportStage::ReadingAnimation);
            const auto& channel = animation.channels[c];
            using enum AnimationTarget;
            AnimationBinding binding;
            if (const auto pointer = pointerTargets.find(&channel); pointer != pointerTargets.end())
                binding = pointer->second;
            else if (channel.target_node)
            {
                binding.index =
                    static_cast<uint32_t>(cgltf_node_index(data.get(), channel.target_node));
                switch (channel.target_path)
                {
                case cgltf_animation_path_type_translation:
                    binding.target = Translation;
                    break;
                case cgltf_animation_path_type_rotation:
                    binding.target = Rotation;
                    break;
                case cgltf_animation_path_type_scale:
                    binding.target = Scale;
                    break;
                case cgltf_animation_path_type_weights:
                    binding.target = Weights;
                    break;
                default:
                    require(false, "unsupported animation target");
                }
            }
            else
                continue;

            size_t morphCount = 0;
            if (binding.target >= BaseColor)
            {
                binding.index = materialIndices[binding.index];
                if (binding.index == UINT32_MAX)
                    continue;
                if (binding.target >= TextureOffset &&
                    !(materialInfo[binding.index].animatedSlots & (1u << binding.element)))
                    continue; // This texture is unused by the material's shading model.
            }
            else
            {
                binding.index = sceneIndices[binding.index];
                if (binding.index == noParentNode)
                    continue;
                const auto& node = model.scene.nodes[binding.index];
                require(!node.matrix || binding.target == Weights || binding.target == Visibility,
                        "invalid node animation");
                morphCount = node.morphBounds.size();
            }
            require(channel.sampler && channel.sampler->input && channel.sampler->output,
                    "missing animation sampler");
            auto& track = clip.tracks.emplace_back();
            track.binding = binding;
            require(readAnimationTrack(*channel.sampler, track, morphCount),
                    "invalid animation keyframes");
            clip.duration = std::max(clip.duration, track.times.back());
        }
        if (!clip.tracks.empty())
            model.scene.clips.push_back(std::move(clip));
    }
}
