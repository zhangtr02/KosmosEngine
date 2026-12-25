#include "Assets/Model/TangentGenerator.h"
#include "GltfData.h"
#include "GltfImporter.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>

using gltf::PrimitiveData;
using gltf::readAccessor;

namespace
{
std::pair<PrimitiveTopology, uint64_t> primitiveLayout(cgltf_primitive_type type, uint64_t count)
{
    using enum PrimitiveTopology;
    switch (type)
    {
    case cgltf_primitive_type_points:
        return {Points, count};
    case cgltf_primitive_type_lines:
        return {Lines, count % 2 == 0 ? count : 0};
    case cgltf_primitive_type_line_loop:
        return {Lines, count >= 2 ? 2 * count : 0};
    case cgltf_primitive_type_line_strip:
        return {Lines, count >= 2 ? 2 * (count - 1) : 0};
    case cgltf_primitive_type_triangles:
        return {Triangles, count % 3 == 0 ? count : 0};
    case cgltf_primitive_type_triangle_strip:
    case cgltf_primitive_type_triangle_fan:
        return {Triangles, count >= 3 ? 3 * (count - 2) : 0};
    default:
        return {Triangles, 0};
    }
}

void expandPrimitiveIndices(cgltf_primitive_type type, size_t count, std::span<uint32_t> indices)
{
    // Expand from the end so the original indices can share the output buffer.
    if (type == cgltf_primitive_type_line_loop || type == cgltf_primitive_type_line_strip)
    {
        if (type == cgltf_primitive_type_line_loop)
        {
            indices[2 * (count - 1)] = indices[count - 1];
            indices.back() = indices.front();
        }
        for (size_t i = count - 1; i > 0; --i)
        {
            const auto a = indices[i - 1], b = indices[i];
            indices[2 * (i - 1)] = a;
            indices[2 * (i - 1) + 1] = b;
        }
    }
    else if (type == cgltf_primitive_type_triangle_strip ||
             type == cgltf_primitive_type_triangle_fan)
    {
        const bool fan = type == cgltf_primitive_type_triangle_fan;
        for (size_t i = count - 2; i > 0; --i)
        {
            auto a = indices[fan ? 0 : i - 1], b = indices[i];
            const auto c = indices[i + 1];
            if (!fan && i % 2 == 0)
                std::swap(a, b);
            indices[3 * (i - 1)] = a;
            indices[3 * (i - 1) + 1] = b;
            indices[3 * (i - 1) + 2] = c;
        }
    }
}

bool readInstanceTransforms(const cgltf_mesh_gpu_instancing& source, std::span<glm::mat4> matrices)
{
    std::vector<NodeTransform> transforms(matrices.size());
    std::vector<glm::vec4> rotations(matrices.size(), glm::vec4(0, 0, 0, 1));
    for (const auto& attribute : std::span(source.attributes, source.attributes_count))
    {
        const std::string_view name(attribute.name);
        const auto& accessor = *attribute.data;
        if (name.starts_with('_'))
            continue;
        const bool normalizedRotation = name == "ROTATION" && accessor.normalized &&
                                        (accessor.component_type == cgltf_component_type_r_8 ||
                                         accessor.component_type == cgltf_component_type_r_16);
        if (accessor.component_type != cgltf_component_type_r_32f && !normalizedRotation)
            return false;
        if (name == "ROTATION")
        {
            if (accessor.type != cgltf_type_vec4 ||
                !readAccessor(accessor, matrices.size(),
                              [&](size_t i)
                              {
                                  return glm::value_ptr(rotations[i]);
                              }))
                return false;
        }
        else
        {
            if ((name != "TRANSLATION" && name != "SCALE") || accessor.type != cgltf_type_vec3)
                return false;
            const auto member =
                name == "TRANSLATION" ? &NodeTransform::translation : &NodeTransform::scale;
            if (!readAccessor(accessor, matrices.size(),
                              [&](size_t i)
                              {
                                  return glm::value_ptr(transforms[i].*member);
                              }))
                return false;
        }
    }
    for (size_t i = 0; i < matrices.size(); ++i)
    {
        const auto& q = rotations[i];
        const float length = glm::length(q);
        const auto& scale = transforms[i].scale;
        if (!std::isfinite(length) || length == 0.0f || double(scale.x) * scale.y * scale.z < 0.0)
            return false;
        transforms[i].rotation = glm::quat(q.w, q.x, q.y, q.z) / length;
        matrices[i] = transforms[i].matrix();
        if (!std::ranges::all_of(std::span(glm::value_ptr(matrices[i]), 16),
                                 [](float value)
                                 {
                                     return std::isfinite(value);
                                 }))
            return false;
    }
    return true;
}

bool readSkinInfluences(const PrimitiveData& geometry, std::span<Vertex> vertices,
                        size_t jointCount)
{
    std::vector<glm::vec4> indices(vertices.size()), weights(vertices.size());
    int sets = 0;
    for (const auto& attr : std::span(geometry.source.attributes, geometry.source.attributes_count))
        if (attr.type == cgltf_attribute_type_joints || attr.type == cgltf_attribute_type_weights)
            ++sets;
    if (!sets || sets % 2)
        return false;
    for (int set = 0; set < sets / 2; ++set)
    {
        const auto* j = cgltf_find_accessor(&geometry.source, cgltf_attribute_type_joints, set);
        const auto* w = cgltf_find_accessor(&geometry.source, cgltf_attribute_type_weights, set);
        if (!j || !w || j->type != cgltf_type_vec4 || w->type != cgltf_type_vec4 || j->normalized ||
            (j->component_type != cgltf_component_type_r_8u &&
             j->component_type != cgltf_component_type_r_16u))
            return false;
        if (w->component_type != cgltf_component_type_r_32f &&
            !(w->normalized && (w->component_type == cgltf_component_type_r_8u ||
                                w->component_type == cgltf_component_type_r_16u)))
            return false;
        if (!geometry.read(*j, cgltf_attribute_type_joints, set,
                           [&](size_t i)
                           {
                               return glm::value_ptr(indices[i]);
                           }) ||
            !geometry.read(*w, cgltf_attribute_type_weights, set,
                           [&](size_t i)
                           {
                               return glm::value_ptr(weights[i]);
                           }))
            return false;
        for (size_t i = 0; i < vertices.size(); ++i)
            for (int c = 0; c < 4; ++c)
            {
                const auto joint = static_cast<uint16_t>(indices[i][c]);
                const float weight = weights[i][c];
                if (joint >= jointCount || !std::isfinite(weight) || weight < 0 || weight > 1)
                    return false;
                vertices[i].addInfluence(joint, weight);
            }
    }
    for (auto& vertex : vertices)
        if (!vertex.normalizeWeights())
            return false;
    return true;
}

bool readMorphTargets(const cgltf_primitive& primitive, std::span<Vertex> vertices,
                      std::vector<MorphDelta>& deltas, std::span<Aabb> bounds)
{
    const auto count = bounds.size();
    if (primitive.targets_count != count)
        return false;
    if (!count)
        return true;
    const auto first = deltas.size();
    if (vertices.size() > (UINT32_MAX - first) / count)
        return false;
    deltas.resize(first + vertices.size() * count);
    for (size_t vertex = 0; vertex < vertices.size(); ++vertex)
        vertices[vertex].morph = {static_cast<uint32_t>(first + vertex * count),
                                  static_cast<uint32_t>(count)};

    for (size_t target = 0; target < count; ++target)
    {
        const auto& source = primitive.targets[target];
        for (size_t i = 0; i < source.attributes_count; ++i)
        {
            const auto& attribute = source.attributes[i];
            glm::vec4 MorphDelta::* member = nullptr;
            if (attribute.type == cgltf_attribute_type_position)
                member = &MorphDelta::position;
            else if (attribute.type == cgltf_attribute_type_normal)
                member = &MorphDelta::normal;
            else if (attribute.type == cgltf_attribute_type_tangent)
                member = &MorphDelta::tangent;
            if (!member)
                continue;
            const auto& accessor = *attribute.data;
            if (accessor.count != vertices.size() || accessor.type != cgltf_type_vec3 ||
                (accessor.component_type != cgltf_component_type_r_32f &&
                 accessor.component_type != cgltf_component_type_r_8 &&
                 accessor.component_type != cgltf_component_type_r_16) ||
                !readAccessor(accessor, vertices.size(),
                              [&](size_t vertex)
                              {
                                  return glm::value_ptr(deltas[first + vertex * count + target].*
                                                        member);
                              }))
                return false;
            for (size_t vertex = 0; vertex < vertices.size(); ++vertex)
            {
                auto& delta = deltas[first + vertex * count + target].*member;
                for (int axis = 0; axis < 3; ++axis)
                {
                    if (!std::isfinite(delta[axis]))
                        return false;
                }
            }
        }
        for (size_t vertex = 0; vertex < vertices.size(); ++vertex)
        {
            const glm::vec3 delta(deltas[first + vertex * count + target].position);
            bounds[target].expand(delta);
        }
    }
    return true;
}

template <typename Output>
bool readTextureCoordinates(const PrimitiveData& geometry, const cgltf_texture_view& view,
                            size_t count, bool animated, Output output)
{
    const auto& transform = view.transform;
    const int uvSet =
        view.has_transform && transform.has_texcoord ? transform.texcoord : view.texcoord;
    const auto* accessor =
        uvSet >= 0 ? cgltf_find_accessor(&geometry.source, cgltf_attribute_type_texcoord, uvSet)
                   : nullptr;
    if (!accessor || accessor->type != cgltf_type_vec2 ||
        !geometry.read(*accessor, cgltf_attribute_type_texcoord, uvSet, output))
        return false;
    glm::vec2 u(1, 0), v(0, 1), offset(0);
    if (view.has_transform && !animated)
    {
        const float c = std::cos(transform.rotation), s = std::sin(transform.rotation);
        // Positive rotation is counterclockwise with V pointing down.
        u = {c * transform.scale[0], -s * transform.scale[0]};
        v = {s * transform.scale[1], c * transform.scale[1]};
        offset = glm::make_vec2(transform.offset);
    }
    for (size_t i = 0; i < count; ++i)
    {
        auto* uv = output(i);
        const auto point = offset + u * uv[0] + v * uv[1];
        if (!std::isfinite(point.x) || !std::isfinite(point.y))
            return false;
        uv[0] = point.x;
        uv[1] = point.y;
    }
    return true;
}

bool generateFlatNormals(std::vector<Vertex>& vertices, size_t base, std::span<uint32_t> indices,
                         bool indexed)
{
    if (indexed)
    {
        if (indices.size() > INT32_MAX - base)
            return false;
        const auto original = std::span(vertices).subspan(base);
        const std::vector<Vertex> source(original.begin(), original.end());
        vertices.resize(base + indices.size());
        for (size_t i = 0; i < indices.size(); ++i)
            vertices[base + i] = source[indices[i]];
        std::iota(indices.begin(), indices.end(), 0u);
    }

    for (size_t i = 0; i < indices.size(); i += 3)
    {
        auto& a = vertices[base + i];
        auto& b = vertices[base + i + 1];
        auto& c = vertices[base + i + 2];
        const auto area = glm::cross(glm::dvec3(b.position) - glm::dvec3(a.position),
                                     glm::dvec3(c.position) - glm::dvec3(a.position));
        const auto length = glm::length(area);
        const auto normal = length > 0.0 ? glm::vec3(area / length) : glm::vec3(0, 1, 0);
        a.normal = b.normal = c.normal = normal;
    }
    return true;
}
} // namespace

uint32_t GltfImporter::getSkin(const cgltf_skin* skin, bool hasMorphs)
{
    if (!skin)
        return noSkin;
    // Morph weights belong to a node. Its joint bounds must use that node's displacements.
    uint32_t unique = noSkin;
    auto& offset = hasMorphs ? unique : skinOffsets[cgltf_skin_index(data.get(), skin)];
    if (offset != noSkin)
        return offset;
    require(skin->joints_count > 0 && skin->joints_count <= UINT32_MAX - model.scene.joints.size(),
            "invalid skin size");
    offset = static_cast<uint32_t>(model.scene.joints.size());
    const auto* accessor = skin->inverse_bind_matrices;
    std::vector<glm::mat4> matrices(skin->joints_count, glm::mat4(1.0f));
    if (accessor)
    {
        require(accessor->type == cgltf_type_mat4 &&
                    accessor->component_type == cgltf_component_type_r_32f &&
                    accessor->count >= skin->joints_count,
                "invalid inverse bind accessor");
        matrices.resize(accessor->count);
        require(readAccessor(*accessor, accessor->count,
                             [&](size_t i)
                             {
                                 return glm::value_ptr(matrices[i]);
                             }),
                "cannot read inverse bind matrices");
    }
    for (size_t i = 0; i < skin->joints_count; ++i)
    {
        const auto joint = sceneIndices[cgltf_node_index(data.get(), skin->joints[i])];
        require(joint != noParentNode, "skin joint is outside the active scene");
        const auto& inverseBind = matrices[i];
        const auto rest = model.scene.restWorld[joint] * inverseBind;
        require(std::ranges::all_of(std::span(glm::value_ptr(rest), 16),
                                    [](float value)
                                    {
                                        return std::isfinite(value);
                                    }),
                "invalid inverse bind matrix");
        model.scene.joints.push_back({joint, inverseBind});
        model.scene.restJoints.push_back(rest);
    }
    return offset;
}

void GltfImporter::readMeshes()
{
    skinOffsets.resize(data->skins_count, noSkin);
    materialIndices.resize(data->materials_count + 1, UINT32_MAX);
    for (uint32_t nodeIndex = 0; nodeIndex < sceneSources.size(); ++nodeIndex)
    {
        const auto* node = sceneSources[nodeIndex];
        if (!node->mesh)
            continue;
        const bool instanced = node->has_mesh_gpu_instancing;
        auto& sceneNode = model.scene.nodes[nodeIndex];
        const auto morphCount =
            node->mesh->primitives_count ? node->mesh->primitives[0].targets_count : 0;
        require(!instanced || (!node->skin && !morphCount),
                "instancing with skinning or morph targets is unsupported");
        const auto skin = getSkin(node->skin, morphCount != 0);
        std::span<glm::mat4> transforms;
        uint32_t firstInstance = 0, instanceCount = 1;
        if (instanced)
        {
            const auto& attributes = node->mesh_gpu_instancing;
            const auto count = attributes.attributes[0].data->count;
            const auto start = model.instanceTransforms.size();
            require(count > 0 && count <= UINT32_MAX - start, "invalid instance count");
            model.instanceTransforms.resize(start + count);
            transforms = std::span(model.instanceTransforms).subspan(start, count);
            require(readInstanceTransforms(attributes, transforms),
                    "invalid or unsupported instance transforms");
            firstInstance = static_cast<uint32_t>(start + 1);
            instanceCount = static_cast<uint32_t>(count);
        }
        if (morphCount)
        {
            const auto* weights = node->weights ? node->weights : node->mesh->weights;
            const auto weightCount =
                node->weights ? node->weights_count : node->mesh->weights_count;
            require((!weights || weightCount == morphCount) &&
                        morphCount <= UINT32_MAX - model.scene.restWeights.size(),
                    "invalid default morph weights");
            sceneNode.morphOffset = static_cast<uint32_t>(model.scene.restWeights.size());
            sceneNode.morphBounds.resize(morphCount);
            for (size_t target = 0; target < morphCount; ++target)
            {
                const float weight = weights ? weights[target] : 0.0f;
                require(std::isfinite(weight), "invalid default morph weight");
                model.scene.restWeights.push_back(weight);
            }
        }
        MeshContext mesh{nodeIndex, skin, firstInstance, instanceCount, {}};
        for (const auto& primitive :
             std::span(node->mesh->primitives, node->mesh->primitives_count))
        {
            const auto base = model.primitives.size();
            appendPrimitive(mesh, primitive, primitive.material);
            std::unordered_map<const cgltf_material*, size_t> alternatives;
            for (const auto& mapping : std::span(primitive.mappings, primitive.mappings_count))
            {
                if (mapping.material == primitive.material)
                    continue;
                const auto variant = static_cast<uint32_t>(mapping.variant);
                auto& exclusions = model.primitives[base].variants;
                require(std::ranges::find(exclusions, variant) == exclusions.end(),
                        "duplicate material variant mapping");
                exclusions.push_back(variant);
                const auto [choice, inserted] =
                    alternatives.try_emplace(mapping.material, model.primitives.size());
                if (inserted)
                {
                    appendPrimitive(mesh, primitive, mapping.material);
                    model.primitives.back().defaultMaterial = false;
                }
                model.primitives[choice->second].variants.push_back(variant);
            }
        }
        if (instanced && node->mesh->primitives_count)
        {
            Aabb instancedBounds;
            for (const auto& transform : transforms)
            {
                instancedBounds.expand(mesh.bounds.transformed(transform));
                model.bounds.expand(
                    mesh.bounds.transformed(model.scene.restWorld[nodeIndex] * transform));
            }
            sceneNode.meshBounds = instancedBounds;
        }
        else if (skin == noSkin && node->mesh->primitives_count)
            sceneNode.meshBounds = mesh.bounds;
    }
    require(!model.primitives.empty(), "no drawable meshes");
    const auto& [minimum, maximum] = model.bounds;
    const auto size = maximum - minimum;
    const float longest = std::max({size.x, size.y, size.z});
    require(std::isfinite(longest) && (longest > 0.0f || data->animations_count != 0 ||
                                       std::ranges::any_of(model.primitives,
                                                           [](const MeshPrimitive& meshPrimitive)
                                                           {
                                                               return meshPrimitive.topology ==
                                                                      PrimitiveTopology::Points;
                                                           })),
            "empty model bounds");
    require(std::isfinite(model.bounds.radius()), "invalid model radius");
}

void GltfImporter::appendPrimitive(MeshContext& mesh, const cgltf_primitive& primitive,
                                   const cgltf_material* source)
{
    auto& [nodeIndex, skin, firstInstance, instanceCount, localBounds] = mesh;
    auto& sceneNode = model.scene.nodes[nodeIndex];
    const auto* node = sceneSources[nodeIndex];
    const auto morphCount = sceneNode.morphBounds.size();
    const bool instanced = firstInstance != 0;
    if (progress)
        progress(ImportStage::BuildingMeshes);
    const auto materialIndex = getMaterial(source);
    const auto* positions = cgltf_find_accessor(&primitive, cgltf_attribute_type_position, 0);
    require(positions, "POSITION is required");
    const auto sourceCount = primitive.indices ? primitive.indices->count : positions->count;
    require(sourceCount <= UINT32_MAX, "too many source indices");
    const auto [topology, indexCount] = primitiveLayout(primitive.type, sourceCount);
    const bool triangles = topology == PrimitiveTopology::Triangles;
    const auto* normals = cgltf_find_accessor(&primitive, cgltf_attribute_type_normal, 0);
    const auto* colors = cgltf_find_accessor(&primitive, cgltf_attribute_type_color, 0);
    const auto& views = materialInfo[materialIndex].views;
    const auto& material = model.materials[materialIndex];
    require(!instanced || material.alphaMode != AlphaMode::Blend,
            "alpha blending on instanced meshes is unsupported");
    const auto uvSlots = materialInfo[materialIndex].animatedSlots;
    const bool animatedNormalUv = (uvSlots & (1u << NormalSlot)) != 0;
    const auto& normalView = views[NormalSlot];
    const auto* tangents =
        normals && (normalView.texture || (!triangles && views[ClearcoatNormalSlot].texture) ||
                    (material.advanced.anisotropy.x > 0 && !views[AnisotropySlot].texture))
            ? cgltf_find_accessor(&primitive, cgltf_attribute_type_tangent, 0)
            : nullptr;
    const auto& normalUV = normalView.transform;
    const bool flipsU = !animatedNormalUv && normalUV.scale[0] < 0.0f;
    const bool flipsV = !animatedNormalUv && normalUV.scale[1] < 0.0f;
    const bool reorientsNormalUV = !animatedNormalUv && normalView.has_transform &&
                                   (normalUV.rotation != 0.0f || flipsU || flipsV);
    require(positions->type == cgltf_type_vec3 && (!normals || normals->type == cgltf_type_vec3) &&
                (!colors || colors->type == cgltf_type_vec3 || colors->type == cgltf_type_vec4) &&
                (!tangents || tangents->type == cgltf_type_vec4),
            "invalid vertex attribute types");
    require(positions->count > 0 && positions->count <= INT32_MAX - model.vertices.size() &&
                indexCount > 0 && indexCount <= UINT32_MAX - model.indices.size(),
            "invalid mesh size");
    PrimitiveData geometry(primitive);
    require(geometry.decode(positions->count, sourceCount, dracoRequired),
            "Draco mesh decode failed or does not match its accessors");
    MeshPrimitive meshPrimitive{static_cast<uint32_t>(model.indices.size()),
                                static_cast<uint32_t>(indexCount),
                                static_cast<int32_t>(model.vertices.size()), materialIndex};
    meshPrimitive.node = nodeIndex;
    meshPrimitive.skin = skin;
    meshPrimitive.morphCount = static_cast<uint32_t>(morphCount);
    meshPrimitive.firstInstance = firstInstance;
    meshPrimitive.instanceCount = instanceCount;
    meshPrimitive.topology = topology;
    meshPrimitive.hasNormals = triangles || normals;
    meshPrimitive.flatMorphNormals = triangles && morphCount && !normals;
    model.vertices.resize(model.vertices.size() + positions->count);
    model.indices.resize(model.indices.size() + indexCount);
    auto indices =
        std::span(model.indices).subspan(meshPrimitive.firstIndex, meshPrimitive.indexCount);
    const auto sourceIndices = indices.first(sourceCount);
    require(geometry.readIndices(sourceIndices), "index read failed");
    for (const auto index : sourceIndices)
        require(index < positions->count, "index exceeds vertex count");
    expandPrimitiveIndices(primitive.type, sourceCount, indices);
    {
        auto vertices = std::span(model.vertices).subspan(meshPrimitive.vertexOffset);
        require(readMorphTargets(primitive, vertices, model.morphDeltas, sceneNode.morphBounds),
                "invalid morph target accessors");
        require(
            geometry.read(positions, cgltf_attribute_type_position, vertices, &Vertex::position) &&
                geometry.read(normals, cgltf_attribute_type_normal, vertices, &Vertex::normal) &&
                geometry.read(colors, cgltf_attribute_type_color, vertices, &Vertex::color) &&
                geometry.read(tangents, cgltf_attribute_type_tangent, vertices, &Vertex::tangent),
            "vertex read failed");
        if (skin != noSkin)
        {
            require(readSkinInfluences(geometry, vertices, node->skin->joints_count),
                    "invalid skin joint indices or weights");
        }
        for (size_t slot = 0; slot < BaseTextureCount; ++slot)
            if (views[slot].texture)
                require(readTextureCoordinates(geometry, views[slot], vertices.size(),
                                               (uvSlots & (1u << slot)) != 0,
                                               [&](size_t i)
                                               {
                                                   return glm::value_ptr(vertices[i].uv[slot]);
                                               }),
                        "missing or invalid texture coordinates");
        const bool anisotropyUv = material.advanced.anisotropy.x > 0 && !tangents &&
                                  !views[AnisotropySlot].texture &&
                                  cgltf_find_accessor(&primitive, cgltf_attribute_type_texcoord, 0);
        if (anisotropyUv || std::ranges::any_of(std::span(views).subspan(BaseTextureCount),
                                                [](const auto& view)
                                                {
                                                    return view.texture != nullptr;
                                                }))
        {
            const auto start = model.advancedUvs.size();
            require(vertices.size() <= (UINT32_MAX - start) / advancedUvPairs,
                    "too many material texture coordinates");
            model.advancedUvs.resize(start + vertices.size() * advancedUvPairs, glm::vec4(0));
            for (size_t i = 0; i < vertices.size(); ++i)
                vertices[i].advancedUv = static_cast<uint32_t>(start + i * advancedUvPairs + 1);
            for (size_t slot = BaseTextureCount; slot < views.size(); ++slot)
                if (views[slot].texture || (slot == AnisotropySlot && anisotropyUv))
                {
                    const auto coord = slot - BaseTextureCount;
                    require(readTextureCoordinates(
                                geometry, views[slot], vertices.size(),
                                (uvSlots & (1u << slot)) != 0,
                                [&](size_t i)
                                {
                                    return glm::value_ptr(
                                               model.advancedUvs[start + i * advancedUvPairs +
                                                                 coord / 2]) +
                                           2 * (coord % 2);
                                }),
                            "missing or invalid advanced material texture coordinates");
                }
        }
        for (auto& vertex : vertices)
        {
            if (!triangles && !tangents)
                vertex.tangent.w = 0.0f;
            require(std::isfinite(vertex.position.x) && std::isfinite(vertex.position.y) &&
                        std::isfinite(vertex.position.z),
                    "invalid vertex position");
            if (colors)
                for (int channel = 0; channel < 4; ++channel)
                {
                    auto& value = vertex.color[channel];
                    require(std::isfinite(value), "invalid vertex color");
                    value = std::clamp(value, 0.0f, 1.0f);
                }
        }
    }
    if (triangles && !normals)
        require(generateFlatNormals(model.vertices, meshPrimitive.vertexOffset, indices,
                                    primitive.indices || geometry.compressed() ||
                                        primitive.type != cgltf_primitive_type_triangles),
                "flat normals exceed the vertex limit");
    const auto vertices = std::span(model.vertices).subspan(meshPrimitive.vertexOffset);
    if (meshPrimitive.hasNormals)
    {
        for (auto& vertex : vertices)
        {
            const float length = glm::length(vertex.normal);
            require(std::isfinite(length) && length > 0.0f, "invalid vertex normal");
            vertex.normal /= length;
        }
    }
    const auto degenerateTangent = [](const Vertex& vertex)
    {
        return glm::length(glm::cross(vertex.normal, glm::vec3(vertex.tangent))) <= 1e-6f;
    };
    const bool needsTangents =
        triangles && normalView.texture &&
        (!tangents || reorientsNormalUV || std::ranges::any_of(vertices, degenerateTangent));
    meshPrimitive.deriveTangent = triangles && (animatedNormalUv || (morphCount && needsTangents));
    if (needsTangents)
    {
        if (tangents)
            for (const auto& vertex : vertices)
                require(std::abs(vertex.tangent.w) == 1.0f, "invalid vertex tangent handedness");
        if (progress)
            progress(ImportStage::GeneratingTangents);
        // Retain the authored sign when reorienting UVs, reversing it for a mirror.
        const float handedness =
            tangents && reorientsNormalUV ? (flipsU == flipsV ? 1.0f : -1.0f) : 0.0f;
        require(generateTangents(model.vertices, meshPrimitive.vertexOffset, indices, handedness),
                "MikkTSpace tangent generation failed");
        if (progress)
            progress(ImportStage::BuildingMeshes);
    }
    for (auto& vertex : std::span(model.vertices).subspan(meshPrimitive.vertexOffset))
    {
        if (needsTangents ? vertex.tangent.w != 0.0f : tangents != nullptr)
        {
            auto tangent = glm::vec3(vertex.tangent);
            tangent -= vertex.normal * glm::dot(vertex.normal, tangent);
            const float tangentLength = glm::length(tangent);
            require(std::isfinite(tangentLength) && tangentLength > 0.0f &&
                        (vertex.tangent.w == 1.0f || vertex.tangent.w == -1.0f),
                    "invalid vertex tangent");
            vertex.tangent = glm::vec4(tangent / tangentLength, vertex.tangent.w);
        }
        if (!instanced)
        {
            const auto position = model.restPosition(meshPrimitive, vertex);
            for (int axis = 0; axis < 3; ++axis)
                require(std::isfinite(position[axis]), "invalid vertex position");
            model.bounds.expand(position);
        }
        localBounds.expand(vertex.position);
        if (skin != noSkin)
            model.includeJointBounds(meshPrimitive, vertex);
    }
    // Opaque Z buckets and transparent sorting both need a primitive-local center.
    Aabb partBounds;
    for (const auto index : indices)
        partBounds.expand(model.vertices[meshPrimitive.vertexOffset + index].position);
    meshPrimitive.center = partBounds.center();
    model.primitives.push_back(std::move(meshPrimitive));
}
