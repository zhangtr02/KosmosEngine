#include "FbxImporter.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace fbx
{
namespace
{
glm::vec4 keyValue(ufbx_vec3 v) { return {vec3(v), 0.0f}; }
glm::vec4 keyValue(ufbx_quat q) { return {float(q.x), float(q.y), float(q.z), float(q.w)}; }

bool appendMorphTrack(AnimationClip& clip, const ufbx_node& node, ufbx_baked_anim& baked,
                      const ufbx_anim& anim, double start)
{
    // A weight track contains one value per target at every sample time.
    std::vector<const ufbx_blend_channel*> channels;
    std::vector<double> times;
    for (const auto* blend : node.mesh->blend_deformers)
        for (const auto* channel : blend->channels)
        {
            if (channel->keyframes.count != 1 || channel->keyframes[0].target_weight == 0.0)
            {
                std::clog << "Using static FBX blend shapes for " << text(node.name)
                          << " (expected one target per channel)\n";
                return false;
            }
            channels.push_back(channel);
            if (const auto* element =
                    ufbx_find_baked_element_by_element_id(&baked, channel->element_id))
                for (const auto& prop : element->props)
                    if (text(prop.name) == "DeformPercent")
                        for (const auto& key : prop.keys)
                            times.push_back(key.time);
        }
    if (times.empty())
        return false;
    std::ranges::sort(times);
    times.erase(std::unique(times.begin(), times.end()), times.end());
    auto& track = clip.tracks.emplace_back();
    track.binding = {AnimationTarget::Weights, node.typed_id};
    track.interpolation = AnimationInterpolation::Linear;
    for (double time : times)
    {
        track.times.push_back(float(time - start));
        for (const auto* channel : channels)
        {
            const auto weight = ufbx_evaluate_blend_weight(&anim, channel, time);
            track.weightValues.push_back(float(weight / channel->keyframes[0].target_weight));
        }
    }
    return times.size() > 1;
}
} // namespace

void appendAnimations(ModelScene& scene, const ufbx_scene& source, const ImportProgress& progress)
{
    if (!source.anim_stacks.count)
        return;

    // Keep transforms affecting meshes or lights, including their parents. Ignore camera paths.
    std::vector<bool> needed(scene.nodes.size());
    for (const auto& joint : scene.joints)
        needed[joint.node] = true;
    for (const auto& light : scene.lights)
        needed[light.node] = true;
    for (size_t i = scene.nodes.size(); i-- > 0;)
    {
        const auto& node = scene.nodes[i];
        if (node.meshBounds || !node.morphBounds.empty())
            needed[i] = true;
        if (needed[i] && node.parent != noParentNode)
            needed[node.parent] = true;
    }

    for (const auto* stack : source.anim_stacks)
    {
        if (progress)
            progress(ImportStage::ReadingAnimation);
        ufbx_bake_opts options{};
        options.key_reduction_enabled = true;
        options.key_reduction_rotation = true;
        ufbx_error error{};
        const std::unique_ptr<ufbx_baked_anim, decltype(&ufbx_free_baked_anim)> baked(
            ufbx_bake_anim(&source, stack->anim, &options, &error), ufbx_free_baked_anim);
        if (!baked)
            throw std::runtime_error("Cannot bake FBX animation: " +
                                     std::string(text(error.description)));

        // Keys can extend beyond the authored take or start at a non-zero time.
        const bool hasRange = baked->playback_duration > 0.0;
        const double start = hasRange ? baked->playback_time_begin : baked->key_time_min;
        const double end = hasRange ? baked->playback_time_end : baked->key_time_max;
        AnimationClip clip;
        clip.name = stack->name.length ? std::string(text(stack->name))
                                       : "Animation " + std::to_string(scene.clips.size() + 1);
        clip.duration = static_cast<float>(end - start);
        bool animated = false;
        for (const auto& node : baked->nodes)
        {
            if (!needed[node.typed_id])
                continue;
            const auto& rest = source.nodes[node.typed_id]->local_transform;
            const auto addTrack =
                [&](AnimationTarget target, const auto& keys, bool constant, auto restValue)
            {
                if (!keys.count || (constant && keyValue(keys[0].value) == keyValue(restValue)))
                    return;
                auto& track = clip.tracks.emplace_back();
                track.binding = {target, node.typed_id};
                track.interpolation = AnimationInterpolation::Linear;
                const size_t count = constant ? 1 : keys.count;
                track.times.reserve(count);
                track.values.reserve(count);
                for (size_t i = 0; i < count; ++i)
                {
                    track.times.push_back(static_cast<float>(keys[i].time - start));
                    track.values.push_back(keyValue(keys[i].value));
                }
                animated |= count > 1;
            };
            addTrack(AnimationTarget::Translation, node.translation_keys, node.constant_translation,
                     rest.translation);
            addTrack(AnimationTarget::Rotation, node.rotation_keys, node.constant_rotation,
                     rest.rotation);
            addTrack(AnimationTarget::Scale, node.scale_keys, node.constant_scale, rest.scale);
        }
        for (const auto* node : source.nodes)
            if (!scene.nodes[node->typed_id].morphBounds.empty())
                animated |= appendMorphTrack(clip, *node, *baked, *stack->anim, start);
        if (animated && clip.duration > 0.0f)
            scene.clips.push_back(std::move(clip));
    }
}
} // namespace fbx
