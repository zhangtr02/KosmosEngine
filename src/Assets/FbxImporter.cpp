#include "FbxImporter.h"
#include "Tangents.h"
#include "TextureImporter.h"

#include <cmath>
#include <cstring>
#include <exception>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <ufbx.h>
#include <unordered_map>

namespace
{
namespace fs = std::filesystem;

std::string_view text(ufbx_string value) { return {value.data, value.length}; }

glm::vec3 vec3(ufbx_vec3 value) { return {float(value.x), float(value.y), float(value.z)}; }

glm::mat4 matrix(const ufbx_matrix& source)
{
    glm::mat4 result(1);
    for (int column = 0; column < 4; ++column)
        result[column] = glm::vec4(vec3(source.cols[column]), column == 3 ? 1.0f : 0.0f);
    return result;
}

ModelBounds emptyBounds()
{
    const glm::vec3 limit(std::numeric_limits<float>::max());
    return {limit, -limit};
}

void appendLight(ModelScene& scene, const ufbx_node& node)
{
    const auto* light = node.light;
    if (!light || !light->cast_light)
        return;
    const float intensity = static_cast<float>(light->intensity);
    if (!std::isfinite(intensity) || intensity <= 0.0f)
        return;

    PunctualLightType type;
    glm::vec2 coneCosines(0.0f);
    switch (light->type)
    {
    case UFBX_LIGHT_POINT:
        type = PunctualLightType::Point;
        break;
    case UFBX_LIGHT_DIRECTIONAL:
        type = PunctualLightType::Directional;
        break;
    case UFBX_LIGHT_SPOT:
    {
        type = PunctualLightType::Spot;
        const float innerDegrees = static_cast<float>(light->inner_angle);
        const float outerDegrees = static_cast<float>(light->outer_angle);
        if (!std::isfinite(innerDegrees) || !std::isfinite(outerDegrees) || outerDegrees < 0.0f)
            return;
        // FBX gives the opening angles. The shader measures from the cone axis.
        const float outer = outerDegrees > 0.0f ? std::min(outerDegrees, 180.0f) : 45.0f;
        const float inner = std::clamp(innerDegrees, 0.0f, outer);
        coneCosines = {std::cos(glm::radians(inner * 0.5f)), std::cos(glm::radians(outer * 0.5f))};
        break;
    }
    default:
        return;
    }

    // ufbx's none, linear, quadratic and cubic decay values are the inverse-distance exponents.
    scene.lights.push_back({.node = node.typed_id,
                            .type = type,
                            .color = vec3(light->color),
                            .intensity = intensity,
                            .range = 0.0f,
                            .coneCosines = coneCosines,
                            .localDirection = vec3(light->local_direction),
                            .distanceDecay = static_cast<float>(light->decay),
                            .castsShadows = light->cast_shadows,
                            // Treat each authored FBX intensity percentage point as one lux or cd.
                            // ufbx reports that percentage divided by 100.
                            .intensityScale = 100.0f});
}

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

uint32_t appendDeformers(ModelScene& scene, const ufbx_node& node, const ufbx_mesh& mesh)
{
    auto& target = scene.nodes[node.typed_id];
    target.morphOffset = static_cast<uint32_t>(scene.restWeights.size());
    for (const auto* blend : mesh.blend_deformers)
        for (const auto* channel : blend->channels)
            for (const auto& key : channel->keyframes)
            {
                if (scene.restWeights.size() >= UINT32_MAX)
                    throw std::runtime_error("Too many FBX morph targets");
                scene.restWeights.push_back(float(key.effective_weight));
                target.morphBounds.push_back(emptyBounds());
            }

    if (!mesh.skin_deformers.count)
        return noSkin;
    if (mesh.skin_deformers.count > 1)
        throw std::runtime_error("Multiple skin deformers on one FBX mesh are unsupported");
    const auto& skin = *mesh.skin_deformers[0];
    if (skin.vertices.count != mesh.num_vertices)
        throw std::runtime_error("Invalid FBX skin vertex count");
    if (skin.clusters.count > UINT16_MAX ||
        scene.joints.size() + skin.clusters.count + 1 > UINT32_MAX)
        throw std::runtime_error("Too many FBX joints");
    const auto offset = static_cast<uint32_t>(scene.joints.size());
    for (const auto* cluster : skin.clusters)
    {
        if (!cluster->bone_node)
            throw std::runtime_error("FBX skin references a missing bone");
        scene.joints.push_back({cluster->bone_node->typed_id, matrix(cluster->geometry_to_bone)});
        scene.restJoints.push_back(matrix(cluster->geometry_to_world));
    }
    // A partially skinned mesh can have unweighted vertices. They follow the mesh node.
    scene.joints.push_back({node.typed_id});
    scene.restJoints.push_back(matrix(node.node_to_world));
    return offset;
}

void readSkin(Vertex& vertex, const ufbx_skin_deformer& skin, uint32_t controlPoint)
{
    const auto& source = skin.vertices[controlPoint];
    // ufbx sorts influences by descending weight. Approximate DQ skins with linear blending.
    for (uint32_t i = 0; i < std::min(source.num_weights, 4u); ++i)
    {
        const auto& w = skin.weights[source.weight_begin + i];
        vertex.addInfluence(static_cast<uint16_t>(w.cluster_index), float(w.weight));
    }
    if (!vertex.normalizeWeights())
    {
        vertex.joints[0] = static_cast<uint16_t>(skin.clusters.count);
        vertex.weights = {1, 0, 0, 0};
    }
}

void appendMorphs(Model& model, const ufbx_mesh& mesh, const Draw& draw, Vertex& vertex)
{
    const uint32_t point = vertex.morph[0];
    auto& bounds = model.scene.nodes[draw.node].morphBounds;
    if (draw.morphCount > UINT32_MAX - model.morphDeltas.size())
        throw std::runtime_error("Too many FBX morph deltas");
    vertex.morph = {static_cast<uint32_t>(model.morphDeltas.size()), draw.morphCount};
    size_t target = 0;
    for (const auto* blend : mesh.blend_deformers)
        for (const auto* channel : blend->channels)
            for (const auto& key : channel->keyframes)
            {
                auto& delta = model.morphDeltas.emplace_back();
                const auto& shape = *key.shape;
                const auto index = ufbx_get_blend_shape_offset_index(&shape, point);
                if (index != UFBX_NO_INDEX)
                {
                    // Blender can store a vertex mask in addition to the channel weight.
                    const float mask = index < shape.offset_weights.count
                                           ? float(shape.offset_weights[index])
                                           : 1.0f;
                    delta.position = keyValue(shape.position_offsets[index]) * mask;
                    if (index < shape.normal_offsets.count)
                        delta.normal = keyValue(shape.normal_offsets[index]) * mask;
                }
                const auto d = glm::vec3(delta.position);
                bounds[target].minimum = glm::min(bounds[target].minimum, d);
                bounds[target].maximum = glm::max(bounds[target].maximum, d);
                ++target;
            }
}

struct FbxMaterial
{
    uint32_t index{};
    std::array<const ufbx_texture*, BaseTextureCount> textures{};
    const ufbx_texture* baseColor{};
    const ufbx_texture* roughness{};
    const ufbx_texture* metalness{};
    const ufbx_texture* opacity{};
    bool glossiness{};
};

// Resolve files while reading the scene. Decode and combine channels only after staging.
class MaterialTable
{
  public:
    explicit MaterialTable(const fs::path& source) : directory_(source.parent_path()) {}
    const FbxMaterial& get(Model& model, const ufbx_material* source);
    void finish(Model& model, const fs::path& directory, const ImportProgress& progress);
    std::vector<fs::path> dependencies;

  private:
    const ufbx_texture* resolve(const ufbx_material_map& map);
    fs::path directory_;
    std::unordered_map<const ufbx_texture*, TextureSource> images_;
    std::unordered_map<const ufbx_material*, size_t> indices_;
    std::vector<FbxMaterial> materials_;
};

fs::path texturePath(const ufbx_texture& texture)
{
    const auto name =
        texture.relative_filename.length ? texture.relative_filename : texture.absolute_filename;
    std::string path(name.data, name.length);
    std::ranges::replace(path, '\\', '/');
    return utf8Path(path).lexically_normal();
}

float factor(const ufbx_material_map& map, float fallback)
{
    return map.has_value ? std::clamp(float(map.value_real), 0.0f, 1.0f) : fallback;
}

glm::vec3 color(const ufbx_material_map& map, float fallback)
{
    return map.has_value ? vec3(map.value_vec3) : glm::vec3(fallback);
}

// Bake separate scalar images into the same texture layouts used by the glTF shaders.
// Sample the red channel at texel centers if the input resolutions differ.
TextureSource packChannels(const TextureSource& first, const TextureSource& second, bool baseColor,
                           bool glossiness = false)
{
    const auto read = [](const TextureSource& source)
    {
        if (!source.hasImage())
            return DecodedTexture{};
        auto image = decodeTexture(source, 16384);
        if (image.format != TextureFormat::Rgba8)
            throw std::runtime_error("Cannot repack block-compressed FBX scalar maps");
        return image;
    };
    const auto a = read(first), b = read(second);
    const auto& reference = a.data ? a : b;
    const auto width = reference.width, height = reference.height;
    const size_t size = size_t(width) * height * 4;
    auto pixels = std::make_shared_for_overwrite<uint8_t[]>(size);
    for (uint32_t y = 0; y < height; ++y)
        for (uint32_t x = 0; x < width; ++x)
        {
            const auto* src = a.data ? a.data.get() + (size_t(y) * width + x) * 4 : nullptr;
            const auto u = (2 * x + 1) * b.width / (2 * width);
            const auto v = (2 * y + 1) * b.height / (2 * height);
            const uint8_t scalar = b.data ? b.data.get()[(size_t(v) * b.width + u) * 4] : 255;
            auto* dst = pixels.get() + (size_t(y) * width + x) * 4;
            if (baseColor)
            {
                std::fill_n(dst, 3, uint8_t(255));
                if (src)
                    std::copy_n(src, 3, dst);
                dst[3] = scalar;
            }
            else
            {
                dst[0] = dst[3] = 255;
                dst[1] = src ? (glossiness ? 255 - src[0] : src[0]) : 255;
                dst[2] = scalar;
            }
        }
    TextureSource result;
    result.encoding = TextureEncoding::Rgba8;
    result.embedded = {{pixels, pixels.get()}, size};
    result.extent = {width, height};
    return result;
}

const ufbx_texture* MaterialTable::resolve(const ufbx_material_map& map)
{
    const auto* texture = map.texture;
    if (!texture || !map.texture_enabled || map.feature_disabled)
        return nullptr;
    if (texture->type != UFBX_TEXTURE_FILE)
    {
        if (texture->file_textures.count != 1)
            return nullptr;
        texture = texture->file_textures[0];
    }
    if (const auto it = images_.find(texture); it != images_.end())
        return it->second.hasImage() ? texture : nullptr;

    auto& image = images_[texture];
    const auto name = texturePath(*texture);
    if (texture->content.size)
    {
        const auto size = texture->content.size;
        if (size > INT32_MAX)
            throw std::runtime_error("Embedded FBX texture is too large");
        auto bytes = std::make_shared_for_overwrite<uint8_t[]>(size);
        std::memcpy(bytes.get(), texture->content.data, size);
        image.embedded = {{bytes, bytes.get()}, size};
    }
    else
    {
        // Exporters often leave the author's absolute path in the relative filename field.
        // Only stage files inside the model directory. StagedModel also checks canonical paths.
        for (const auto& candidate :
             {name, name.filename(), fs::path("textures") / name.filename()})
        {
            if (candidate.empty() || candidate.has_root_path() || *candidate.begin() == ".." ||
                pathUtf8(candidate).find(':') != std::string::npos)
                continue;
            std::error_code error;
            if (fs::is_regular_file(directory_ / candidate, error))
            {
                image.path = candidate;
                dependencies.push_back(candidate);
                break;
            }
        }
        if (image.path.empty())
        {
            std::clog << "Missing FBX texture, using material values: " << pathUtf8(name) << '\n';
            return nullptr;
        }
    }
    const auto extension = fileExtension(name);
    if (extension == ".dds")
        image.encoding = TextureEncoding::Dds;
    else if (extension == ".webp")
        image.encoding = TextureEncoding::WebP;
    else if (extension == ".ktx2")
        image.encoding = TextureEncoding::BasisKtx2;
    return texture;
}

const FbxMaterial& MaterialTable::get(Model& model, const ufbx_material* source)
{
    const auto [it, inserted] = indices_.try_emplace(source, materials_.size());
    if (!inserted)
        return materials_[it->second];
    auto& result = materials_.emplace_back();
    result.index = static_cast<uint32_t>(model.materials.size());
    auto& material = model.materials.emplace_back();
    // Use ufbx's normalized PBR properties for both modern and legacy materials.
    material.baseColorFactor = {0.8f, 0.8f, 0.8f, 1.0f};
    material.metallicFactor = 0.0f;
    material.roughnessFactor = 0.5f;
    if (!source)
        return result;

    const auto& pbr = source->pbr;
    auto& slots = result.textures;
    result.baseColor = resolve(pbr.base_color);
    result.opacity = resolve(pbr.opacity);
    slots[BaseColorSlot] = result.baseColor ? result.baseColor : result.opacity;
    slots[NormalSlot] = resolve(pbr.normal_map);
    slots[OcclusionSlot] = resolve(pbr.ambient_occlusion);
    slots[EmissiveSlot] = resolve(pbr.emission_color);

    // The renderer samples roughness and metalness from a single texture.
    result.glossiness = source->features.roughness_as_glossiness.enabled;
    const auto& roughness = result.glossiness ? pbr.glossiness : pbr.roughness;
    result.roughness = resolve(roughness);
    result.metalness = resolve(pbr.metalness);
    slots[MetallicRoughnessSlot] = result.roughness ? result.roughness : result.metalness;
    material.metallicFactor = result.metalness ? 1.0f : factor(pbr.metalness, 0.0f);
    const float scalar = factor(roughness, 0.5f);
    material.roughnessFactor =
        result.roughness ? 1.0f : (result.glossiness ? 1.0f - scalar : scalar);

    float alpha = pbr.base_color.value_components == 4 ? float(pbr.base_color.value_vec4.w) : 1.0f;
    if (pbr.opacity.has_value)
        alpha = float(pbr.opacity.value_real);
    else if (const auto* opacity = ufbx_find_prop(&source->props, "Opacity"))
        alpha = float(opacity->value_real);
    const auto base = color(pbr.base_color, result.baseColor ? 1.0f : 0.8f);
    material.baseColorFactor =
        glm::vec4(base * factor(pbr.base_factor, 1.0f), std::clamp(alpha, 0.0f, 1.0f));
    material.normalScale = slots[NormalSlot] ? 1.0f : 0.0f;
    material.emissiveFactor = color(pbr.emission_color, slots[EmissiveSlot] ? 1.0f : 0.0f);
    if (pbr.emission_factor.has_value)
        material.emissiveStrength = float(pbr.emission_factor.value_real);
    material.doubleSided = source->features.double_sided.enabled;
    material.unlit = source->features.unlit.enabled;
    if (alpha < 1.0f || result.opacity)
    {
        material.alphaMode = AlphaMode::Blend;
        material.doubleSided = true;
    }
    return result;
}

void MaterialTable::finish(Model& model, const fs::path& directory, const ImportProgress& progress)
{
    for (auto& [texture, image] : images_)
        if (!image.path.empty())
            image.path = directory / image.path;

    const auto imageOf = [&](const ufbx_texture* texture)
    {
        return texture ? images_.at(texture) : TextureSource{};
    };
    for (const auto& maps : materials_)
    {
        auto& material = model.materials[maps.index];
        for (size_t slot = 0; slot < MaterialTextureCount; ++slot)
        {
            const auto* texture = slot < BaseTextureCount ? maps.textures[slot] : nullptr;
            auto image = imageOf(texture);
            if (slot == MetallicRoughnessSlot && texture)
                image = packChannels(imageOf(maps.roughness), imageOf(maps.metalness), false,
                                     maps.glossiness);
            if (slot == BaseColorSlot && maps.opacity)
                image = packChannels(imageOf(maps.baseColor), imageOf(maps.opacity), true);
            image.srgb = slot == BaseColorSlot || slot == EmissiveSlot ||
                         slot == SpecularColorSlot || slot == SheenColorSlot ||
                         slot == DiffuseTransmissionColorSlot;
            image.flatNormal = slot == NormalSlot || slot == ClearcoatNormalSlot;
            auto& binding = material.textures[slot];
            binding.image = model.addTexture(std::move(image));
            if (texture)
            {
                if (texture->wrap_u == UFBX_WRAP_CLAMP)
                    binding.sampler.wrapU = TextureWrap::ClampToEdge;
                if (texture->wrap_v == UFBX_WRAP_CLAMP)
                    binding.sampler.wrapV = TextureWrap::ClampToEdge;
            }
        }
    }
    std::vector<std::optional<bool>> cutouts(model.textures.size());
    for (auto& material : model.materials)
    {
        const auto image = material.textures[BaseColorSlot].image;
        if (material.alphaMode == AlphaMode::Opaque &&
            model.textures[image].encoding == TextureEncoding::Dds)
        {
            auto& cutout = cutouts[image];
            if (!cutout)
            {
                if (progress)
                    progress(ImportStage::Reading);
                cutout = hasDdsCutout(model.textures[image]);
            }
            if (*cutout)
            {
                material.alphaMode = AlphaMode::Mask;
                material.doubleSided = true;
            }
        }
        model.scene.restMaterials.push_back(material);
    }
}

void appendMeshPart(Model& model, uint32_t node, const ufbx_mesh& mesh, const ufbx_mesh_part& part,
                    const FbxMaterial& material, uint32_t skin, ModelBounds& meshBounds,
                    const ImportProgress& progress)
{
    const auto morphCount = static_cast<uint32_t>(model.scene.nodes[node].morphBounds.size());
    const size_t count = part.num_triangles * 3;
    if (count > UINT32_MAX - model.indices.size() || count > INT32_MAX - model.vertices.size())
        throw std::runtime_error("FBX mesh exceeds the vertex or index limit");

    // Resolve each texture's FBX UV set once per part.
    std::array<const ufbx_vertex_vec2*, BaseTextureCount> uvSets;
    uvSets.fill(&mesh.vertex_uv);
    for (size_t slot = 0; slot < uvSets.size(); ++slot)
        if (const auto* texture = material.textures[slot]; texture && texture->uv_set.length)
            for (const auto& set : mesh.uv_sets)
                if (text(set.name) == text(texture->uv_set))
                {
                    uvSets[slot] = &set.vertex_uv;
                    break;
                }

    std::vector<Vertex> vertices;
    auto partBounds = emptyBounds();
    vertices.reserve(count);
    std::vector<uint32_t> corners(mesh.max_face_triangles * 3);
    for (uint32_t faceIndex : part.face_indices)
    {
        const auto face = mesh.faces[faceIndex];
        if (face.num_indices < 3)
            continue;
        const auto n = ufbx_triangulate_face(corners.data(), corners.size(), &mesh, face);
        if (n != face.num_indices - 2)
            throw std::runtime_error("Cannot triangulate FBX face");
        const auto cornerCount = n * 3;
        for (uint32_t corner : std::span(corners).first(cornerCount))
        {
            Vertex vertex{};
            vertex.position = vec3(ufbx_get_vertex_vec3(&mesh.vertex_position, corner));
            if (!std::isfinite(glm::dot(vertex.position, vertex.position)))
                throw std::runtime_error("Invalid FBX vertex position");
            const auto controlPoint = mesh.vertex_indices[corner];
            if (skin != noSkin)
                readSkin(vertex, *mesh.skin_deformers[0], controlPoint);
            if (morphCount)
                vertex.morph[0] = controlPoint; // Preserve the control point during indexing.
            if (mesh.vertex_color.exists)
            {
                const auto c = ufbx_get_vertex_vec4(&mesh.vertex_color, corner);
                vertex.color = {float(c.x), float(c.y), float(c.z), float(c.w)};
            }
            const auto normal = mesh.vertex_normal.exists
                                    ? vec3(ufbx_get_vertex_vec3(&mesh.vertex_normal, corner))
                                    : glm::vec3(0);
            const float length = glm::length(normal);
            vertex.normal = length > 0.0f ? normal / length : glm::vec3(0, 1, 0);
            for (size_t slot = 0; slot < uvSets.size(); ++slot)
                if (uvSets[slot]->exists)
                {
                    auto uv = ufbx_get_vertex_vec2(uvSets[slot], corner);
                    if (const auto* texture = material.textures[slot];
                        texture && texture->has_uv_transform)
                    {
                        const auto p =
                            ufbx_transform_position(&texture->uv_to_texture, {uv.x, uv.y, 0});
                        uv = {p.x, p.y};
                    }
                    vertex.uv[slot] = {float(uv.x), 1.0f - float(uv.y)};
                }
            partBounds.minimum = glm::min(partBounds.minimum, vertex.position);
            partBounds.maximum = glm::max(partBounds.maximum, vertex.position);
            vertices.push_back(vertex);
        }
    }
    if (vertices.empty())
        return;

    Draw draw{static_cast<uint32_t>(model.indices.size()), static_cast<uint32_t>(vertices.size()),
              static_cast<int32_t>(model.vertices.size()), material.index};
    draw.node = node;
    draw.skin = skin;
    draw.morphCount = morphCount;
    draw.deriveTangent = morphCount && material.textures[NormalSlot];
    draw.center = (partBounds.minimum + partBounds.maximum) * 0.5f;
    model.indices.resize(model.indices.size() + vertices.size());
    auto indices = std::span(model.indices).subspan(draw.firstIndex, draw.indexCount);
    const ufbx_vertex_stream stream{vertices.data(), vertices.size(), sizeof(Vertex)};
    const auto size =
        ufbx_generate_indices(&stream, 1, indices.data(), indices.size(), nullptr, nullptr);
    if (!size)
        throw std::runtime_error("Cannot index FBX mesh");
    model.vertices.insert(model.vertices.end(), vertices.begin(), vertices.begin() + size);
    if (skin != noSkin || morphCount)
        for (auto& vertex : std::span(model.vertices).subspan(draw.vertexOffset))
        {
            if (morphCount)
                appendMorphs(model, mesh, draw, vertex);
            if (skin != noSkin)
                model.includeJointBounds(draw, vertex);
            const auto position = model.restPosition(draw, vertex);
            model.bounds.minimum = glm::min(model.bounds.minimum, position);
            model.bounds.maximum = glm::max(model.bounds.maximum, position);
        }
    if (material.textures[NormalSlot])
    {
        if (progress)
            progress(ImportStage::GeneratingTangents);
        if (!generateTangents(model.vertices, draw.vertexOffset, indices))
            throw std::runtime_error("Cannot generate FBX tangents");
    }
    meshBounds.minimum = glm::min(meshBounds.minimum, partBounds.minimum);
    meshBounds.maximum = glm::max(meshBounds.maximum, partBounds.maximum);
    model.draws.push_back(std::move(draw));
}

} // namespace

ImportedModel importFbx(const std::filesystem::path& source, const std::filesystem::path& directory,
                        const ImportProgress& progress)
{
    if (progress)
        progress(ImportStage::Reading);
    ufbx_load_opts options{};
    options.file_format = UFBX_FILE_FORMAT_FBX;
    options.target_axes = ufbx_axes_right_handed_y_up;
    options.target_unit_meters = 1.0;
    options.generate_missing_normals = true;
    // Represent FBX geometry offsets and scale inheritance with ordinary child transforms.
    options.geometry_transform_handling = UFBX_GEOMETRY_TRANSFORM_HANDLING_HELPER_NODES;
    options.inherit_mode_handling = UFBX_INHERIT_MODE_HANDLING_HELPER_NODES;
    struct ReadProgress
    {
        const ImportProgress& report;
        std::exception_ptr error;
    } read{progress, {}};
    if (progress)
    {
        options.progress_cb.user = &read;
        options.progress_cb.fn = [](void* user, const ufbx_progress*)
        {
            auto& state = *static_cast<ReadProgress*>(user);
            try
            {
                state.report(ImportStage::Reading);
                return UFBX_PROGRESS_CONTINUE;
            }
            catch (...)
            {
                state.error = std::current_exception();
                return UFBX_PROGRESS_CANCEL;
            }
        };
    }

    ufbx_error error{};
    const auto filename = pathUtf8(source);
    const std::unique_ptr<ufbx_scene, decltype(&ufbx_free_scene)> scene(
        ufbx_load_file(filename.c_str(), &options, &error), ufbx_free_scene);
    if (read.error)
        std::rethrow_exception(read.error);
    if (!scene)
    {
        char message[512];
        ufbx_format_error(message, sizeof(message), &error);
        throw std::runtime_error("Cannot load FBX: " + filename + " (" + message + ")");
    }

    Model model;
    model.bounds = emptyBounds();
    MaterialTable materials(source);
    // ufbx orders parents before children. Keep its typed IDs for meshes, lights and tracks.
    model.scene.nodes.resize(scene->nodes.count);
    for (const auto* node : scene->nodes)
    {
        const auto nodeIndex = node->typed_id;
        auto& modelNode = model.scene.nodes[nodeIndex];
        if (node->parent)
            modelNode.parent = node->parent->typed_id;
        const auto& local = node->local_transform;
        const auto& q = local.rotation;
        modelNode.transform = {vec3(local.translation),
                               {float(q.w), float(q.x), float(q.y), float(q.z)},
                               vec3(local.scale)};
        modelNode.visible = node->visible;
        model.scene.restWorld.push_back(matrix(node->node_to_world));
        model.scene.restVisibility.push_back(
            node->visible && (!node->parent || model.scene.restVisibility[modelNode.parent]));
        appendLight(model.scene, *node);
        const auto* mesh = node->mesh;
        if (!mesh || !mesh->num_triangles)
        {
            if (mesh || node->attrib_type == UFBX_ELEMENT_NURBS_SURFACE ||
                node->attrib_type == UFBX_ELEMENT_NURBS_CURVE ||
                node->attrib_type == UFBX_ELEMENT_LINE_CURVE)
                std::clog << "Skipping non-polygon FBX geometry: " << text(node->name) << '\n';
            continue;
        }
        if (progress)
            progress(ImportStage::BuildingMeshes);
        auto bounds = emptyBounds();
        const auto drawStart = model.draws.size();
        const auto skin = appendDeformers(model.scene, *node, *mesh);
        for (const auto& part : mesh->material_parts)
        {
            if (!part.num_triangles)
                continue;
            const auto* sourceMaterial =
                part.index < node->materials.count ? node->materials.data[part.index] : nullptr;
            const auto& material = materials.get(model, sourceMaterial);
            appendMeshPart(model, nodeIndex, *mesh, part, material, skin, bounds, progress);
        }
        if (model.draws.size() == drawStart)
            continue;

        if (skin == noSkin)
            modelNode.meshBounds = bounds;
        if (skin == noSkin && modelNode.morphBounds.empty())
            includeBounds(model.bounds, bounds, model.scene.restWorld[nodeIndex]);
    }
    model.center = (model.bounds.minimum + model.bounds.maximum) * 0.5f;
    model.radius = glm::length(model.bounds.maximum - model.bounds.minimum) * 0.5f;
    if (!model.radius && !model.draws.empty())
        model.radius = 1.0f;
    if (model.draws.empty() || !std::isfinite(model.radius))
        throw std::runtime_error("FBX has no drawable triangles with finite bounds");

    appendAnimations(model.scene, *scene, progress);

    StagedModel staged(source, directory, materials.dependencies, progress);
    materials.finish(model, staged.file().parent_path(), progress);
    return staged.finish(std::move(model));
}
