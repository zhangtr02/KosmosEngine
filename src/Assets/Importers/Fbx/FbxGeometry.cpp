#include "Assets/Model/TangentGenerator.h"
#include "FbxImporter.h"
#include <cmath>
#include <iostream>
#include <limits>
#include <span>
#include <stdexcept>

namespace fbx
{
namespace
{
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
                target.morphBounds.push_back(Aabb{});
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

void appendMorphs(ImportedModel& model, const ufbx_mesh& mesh, const MeshPrimitive& primitive,
                  Vertex& vertex)
{
    const uint32_t point = vertex.morph[0];
    auto& bounds = model.scene.nodes[primitive.node].morphBounds;
    if (primitive.morphCount > UINT32_MAX - model.morphDeltas.size())
        throw std::runtime_error("Too many FBX morph deltas");
    vertex.morph = {static_cast<uint32_t>(model.morphDeltas.size()), primitive.morphCount};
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
                    delta.position = glm::vec4(vec3(shape.position_offsets[index]), 0.0f) * mask;
                    if (index < shape.normal_offsets.count)
                        delta.normal = glm::vec4(vec3(shape.normal_offsets[index]), 0.0f) * mask;
                }
                const auto d = glm::vec3(delta.position);
                bounds[target].expand(d);
                ++target;
            }
}

void appendMeshPart(ImportedModel& model, uint32_t node, const ufbx_mesh& mesh,
                    const ufbx_mesh_part& part, const FbxMaterial& material, uint32_t skin,
                    Aabb& meshBounds, const ImportProgress& progress)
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
    auto partBounds = Aabb{};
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
            partBounds.expand(vertex.position);
            vertices.push_back(vertex);
        }
    }
    if (vertices.empty())
        return;

    MeshPrimitive primitive{static_cast<uint32_t>(model.indices.size()),
                            static_cast<uint32_t>(vertices.size()),
                            static_cast<int32_t>(model.vertices.size()), material.index};
    primitive.node = node;
    primitive.skin = skin;
    primitive.morphCount = morphCount;
    primitive.deriveTangent = morphCount && material.textures[NormalSlot];
    primitive.center = partBounds.center();
    model.indices.resize(model.indices.size() + vertices.size());
    auto indices = std::span(model.indices).subspan(primitive.firstIndex, primitive.indexCount);
    const ufbx_vertex_stream stream{vertices.data(), vertices.size(), sizeof(Vertex)};
    const auto size =
        ufbx_generate_indices(&stream, 1, indices.data(), indices.size(), nullptr, nullptr);
    if (!size)
        throw std::runtime_error("Cannot index FBX mesh");
    model.vertices.insert(model.vertices.end(), vertices.begin(), vertices.begin() + size);
    if (skin != noSkin || morphCount)
        for (auto& vertex : std::span(model.vertices).subspan(primitive.vertexOffset))
        {
            if (morphCount)
                appendMorphs(model, mesh, primitive, vertex);
            if (skin != noSkin)
                model.includeJointBounds(primitive, vertex);
            const auto position = model.restPosition(primitive, vertex);
            model.bounds.expand(position);
        }
    if (material.textures[NormalSlot])
    {
        if (progress)
            progress(ImportStage::GeneratingTangents);
        if (!generateTangents(model.vertices, primitive.vertexOffset, indices))
            throw std::runtime_error("Cannot generate FBX tangents");
    }
    meshBounds.expand(partBounds);
    model.primitives.push_back(std::move(primitive));
}
} // namespace

void appendMesh(ImportedModel& model, const ufbx_node& node, MaterialTable& materials,
                const ImportProgress& progress)
{
    const auto nodeIndex = node.typed_id;
    auto& modelNode = model.scene.nodes[nodeIndex];
    const auto* mesh = node.mesh;
    if (!mesh || !mesh->num_triangles)
    {
        if (mesh || node.attrib_type == UFBX_ELEMENT_NURBS_SURFACE ||
            node.attrib_type == UFBX_ELEMENT_NURBS_CURVE ||
            node.attrib_type == UFBX_ELEMENT_LINE_CURVE)
            std::clog << "Skipping non-polygon FBX geometry: " << text(node.name) << '\n';
        return;
    }
    if (progress)
        progress(ImportStage::BuildingMeshes);
    auto bounds = Aabb{};
    const auto primitiveStart = model.primitives.size();
    const auto skin = appendDeformers(model.scene, node, *mesh);
    for (const auto& part : mesh->material_parts)
    {
        if (!part.num_triangles)
            continue;
        const auto* sourceMaterial =
            part.index < node.materials.count ? node.materials.data[part.index] : nullptr;
        const auto& material = materials.get(model, sourceMaterial);
        appendMeshPart(model, nodeIndex, *mesh, part, material, skin, bounds, progress);
    }
    if (model.primitives.size() == primitiveStart)
        return;

    if (skin == noSkin)
        modelNode.meshBounds = bounds;
    if (skin == noSkin && modelNode.morphBounds.empty())
        model.bounds.expand(bounds.transformed(model.scene.restWorld[nodeIndex]));
}
} // namespace fbx
