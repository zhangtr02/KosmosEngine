#include "FbxImporter.h"
#include "Tangents.h"
#include "TextureImporter.h"

#include <cmath>
#include <exception>
#include <limits>
#include <stdexcept>
#include <ufbx.h>
#include <unordered_map>

namespace
{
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

std::filesystem::path texturePath(const ufbx_texture& texture)
{
    if (texture.type != UFBX_TEXTURE_FILE || !texture.relative_filename.length)
        throw std::runtime_error("FBX textures must reference local files");
    auto relative = std::string(text(texture.relative_filename));
    std::ranges::replace(relative, '\\', '/');
    return utf8Path(relative).lexically_normal();
}

using TextureSlots = std::array<const ufbx_texture*, BaseTextureCount>;

struct FbxMaterial
{
    uint32_t index{};
    TextureSlots textures{};
};

FbxMaterial addMaterial(Model& model, const ufbx_material* source)
{
    FbxMaterial result{static_cast<uint32_t>(model.materials.size())};
    Material material;
    material.metallicFactor = 0.0f;
    if (source)
    {
        const auto& maps = source->fbx;
        const auto& pbr = source->pbr;
        result.textures[BaseColorSlot] = maps.diffuse_color.texture;
        result.textures[NormalSlot] = maps.normal_map.texture;
        if (pbr.ambient_occlusion.texture_enabled)
            result.textures[OcclusionSlot] = pbr.ambient_occlusion.texture;
        if (pbr.emission_color.texture_enabled)
            result.textures[EmissiveSlot] = pbr.emission_color.texture;

        const auto* specular = maps.specular_color.texture;
        // The legacy Bistro maps provide roughness and metalness in G/B.
        // Only bind AO when the material explicitly specifies an occlusion texture.
        if (specular && specular->relative_filename.length &&
            text(specular->relative_filename).ends_with("_Specular.dds"))
        {
            result.textures[MetallicRoughnessSlot] = specular;
            material.metallicFactor = 1.0f;
        }
        const auto* opacity = ufbx_find_prop(&source->props, "Opacity");
        material.baseColorFactor.a =
            opacity ? std::clamp(float(opacity->value_real), 0.0f, 1.0f) : 1.0f;
        if (!result.textures[BaseColorSlot])
            material.baseColorFactor =
                glm::vec4(vec3(maps.diffuse_color.value_vec3), material.baseColorFactor.a);
        if (pbr.emission_color.has_value)
            material.emissiveFactor = vec3(pbr.emission_color.value_vec3);
        else if (result.textures[EmissiveSlot])
            material.emissiveFactor = glm::vec3(1);
        if (pbr.emission_factor.has_value)
            material.emissiveStrength = static_cast<float>(pbr.emission_factor.value_real);
        material.normalScale = result.textures[NormalSlot] ? 1.0f : 0.0f;
        material.doubleSided = source->features.double_sided.enabled;
    }

    for (size_t slot = 0; slot < MaterialTextureCount; ++slot)
    {
        TextureSource image;
        image.srgb = slot == BaseColorSlot || slot == EmissiveSlot || slot == SpecularColorSlot ||
                     slot == SheenColorSlot || slot == DiffuseTransmissionColorSlot;
        image.flatNormal = slot == NormalSlot || slot == ClearcoatNormalSlot;
        if (slot < result.textures.size() && result.textures[slot])
        {
            image.path = texturePath(*result.textures[slot]);
            if (fileExtension(image.path) == ".dds")
                image.encoding = TextureEncoding::Dds;
        }
        const auto found = std::ranges::find(model.textures, image);
        material.textures[slot].image = static_cast<uint32_t>(found - model.textures.begin());
        if (found == model.textures.end())
            model.textures.push_back(std::move(image));
    }
    if (material.baseColorFactor.a < 1.0f)
    {
        material.alphaMode = AlphaMode::Blend;
        material.doubleSided = true;
    }
    model.materials.push_back(material);
    model.scene.restMaterials.push_back(material);
    return result;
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

void appendAnimations(ModelScene& scene, const ufbx_scene& source, const ImportProgress& progress)
{
    if (!source.anim_stacks.count)
        return;

    // Keep transforms affecting meshes or lights, including their parents. Ignore camera paths.
    std::vector<bool> needed(scene.nodes.size());
    for (const auto& light : scene.lights)
        needed[light.node] = true;
    for (size_t i = scene.nodes.size(); i-- > 0;)
    {
        const auto& node = scene.nodes[i];
        if (node.meshBounds)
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
        if (animated && clip.duration > 0.0f)
            scene.clips.push_back(std::move(clip));
    }
}

void appendMeshPart(Model& model, const ufbx_mesh& mesh, const ufbx_mesh_part& part,
                    const FbxMaterial& material, uint32_t node, ModelBounds& meshBounds,
                    const ImportProgress& progress)
{
    if (part.num_triangles > (UINT32_MAX - model.indices.size()) / 3 ||
        part.num_triangles > (INT32_MAX - model.vertices.size()) / 3)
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
    vertices.reserve(part.num_triangles * 3);
    std::vector<uint32_t> triangles(mesh.max_face_triangles * 3);
    auto bounds = emptyBounds();
    for (uint32_t faceIndex : part.face_indices)
    {
        const auto face = mesh.faces.data[faceIndex];
        if (face.num_indices < 3)
            continue;
        const auto count = ufbx_triangulate_face(triangles.data(), triangles.size(), &mesh, face);
        if (count != face.num_indices - 2)
            throw std::runtime_error("Cannot triangulate FBX face");
        for (uint32_t corner : std::span(triangles).first(size_t(count) * 3))
        {
            Vertex vertex{};
            vertex.position = vec3(ufbx_get_vertex_vec3(&mesh.vertex_position, corner));
            const auto normal = vec3(ufbx_get_vertex_vec3(&mesh.vertex_normal, corner));
            const float length = glm::length(normal);
            vertex.normal = length > 0.0f ? normal / length : glm::vec3(0, 1, 0);
            for (size_t slot = 0; slot < uvSets.size(); ++slot)
                if (uvSets[slot]->exists)
                {
                    const auto uv = ufbx_get_vertex_vec2(uvSets[slot], corner);
                    vertex.uv[slot] = {float(uv.x), 1.0f - float(uv.y)};
                }
            bounds.minimum = glm::min(bounds.minimum, vertex.position);
            bounds.maximum = glm::max(bounds.maximum, vertex.position);
            vertices.push_back(vertex);
        }
    }
    if (vertices.empty())
        return;

    Draw draw{static_cast<uint32_t>(model.indices.size()), static_cast<uint32_t>(vertices.size()),
              static_cast<int32_t>(model.vertices.size()), material.index};
    draw.node = node;
    draw.center = (bounds.minimum + bounds.maximum) * 0.5f;
    model.indices.resize(model.indices.size() + vertices.size());
    auto indices = std::span(model.indices).subspan(draw.firstIndex, draw.indexCount);
    const ufbx_vertex_stream stream{vertices.data(), vertices.size(), sizeof(Vertex)};
    const auto size =
        ufbx_generate_indices(&stream, 1, indices.data(), indices.size(), nullptr, nullptr);
    if (!size)
        throw std::runtime_error("Cannot index FBX mesh");
    model.vertices.insert(model.vertices.end(), vertices.begin(), vertices.begin() + size);
    if (material.textures[NormalSlot])
    {
        if (progress)
            progress(ImportStage::GeneratingTangents);
        if (!generateTangents(model.vertices, draw.vertexOffset, indices))
            throw std::runtime_error("Cannot generate FBX tangents");
    }
    meshBounds.minimum = glm::min(meshBounds.minimum, bounds.minimum);
    meshBounds.maximum = glm::max(meshBounds.maximum, bounds.maximum);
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
    options.ignore_embedded = true;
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
    std::unordered_map<const ufbx_material*, FbxMaterial> materials;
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
        if (!node->mesh)
            continue;
        if (progress)
            progress(ImportStage::BuildingMeshes);
        auto bounds = emptyBounds();
        const auto drawStart = model.draws.size();
        for (const auto& part : node->mesh->material_parts)
        {
            if (!part.num_triangles)
                continue;
            const auto* sourceMaterial =
                part.index < node->materials.count ? node->materials.data[part.index] : nullptr;
            const auto [material, inserted] = materials.try_emplace(sourceMaterial);
            if (inserted)
                material->second = addMaterial(model, sourceMaterial);
            appendMeshPart(model, *node->mesh, part, material->second, nodeIndex, bounds, progress);
        }
        if (model.draws.size() == drawStart)
            continue;

        modelNode.meshBounds = bounds;
        includeBounds(model.bounds, bounds, model.scene.restWorld[nodeIndex]);
    }
    model.center = (model.bounds.minimum + model.bounds.maximum) * 0.5f;
    model.radius = glm::length(model.bounds.maximum - model.bounds.minimum) * 0.5f;
    if (model.draws.empty() || !std::isfinite(model.radius) || model.radius <= 0.0f)
        throw std::runtime_error("FBX has no drawable mesh bounds");

    appendAnimations(model.scene, *scene, progress);

    std::vector<std::filesystem::path> dependencies;
    for (const auto& texture : model.textures)
        if (!texture.path.empty())
            dependencies.push_back(texture.path);
    StagedModel staged(source, directory, dependencies, progress);
    for (auto& texture : model.textures)
        if (!texture.path.empty())
            texture.path = staged.file().parent_path() / texture.path;
    std::vector<std::optional<bool>> cutouts(model.textures.size());
    for (auto& material : model.materials)
    {
        const auto image = material.textures[BaseColorSlot].image;
        if (material.alphaMode != AlphaMode::Opaque ||
            model.textures[image].encoding != TextureEncoding::Dds)
            continue;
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
    return staged.finish(std::move(model));
}
