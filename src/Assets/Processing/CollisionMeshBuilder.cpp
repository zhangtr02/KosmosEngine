#include "CollisionMeshBuilder.h"
#include "Assets/CollisionMesh.h"
#include "Assets/ImportedModel.h"

std::shared_ptr<const CollisionMesh> buildCollisionMesh(const ImportedModel& model)
{
    auto mesh = std::make_shared<CollisionMesh>();
    mesh->positions.reserve(model.vertices.size());
    mesh->indices.reserve(model.indices.size());
    std::vector<uint32_t> remap(model.vertices.size(), UINT32_MAX);
    for (const auto& part : model.primitives)
    {
        if (part.topology != PrimitiveTopology::Triangles || !part.defaultMaterial ||
            !model.scene.restVisibility[part.node] || !part.indexCount)
            continue;

        // Bake morphs and skinning once. Instanced primitives are rigid and keep local vertices.
        const bool deformable = part.skin != noSkin || part.morphCount;
        const auto first = static_cast<uint32_t>(mesh->indices.size());
        const auto base = mesh->positions.size();
        for (uint32_t i = 0; i < part.indexCount; ++i)
        {
            const auto index = part.vertexOffset + model.indices[part.firstIndex + i];
            auto& dest = remap[index];
            if (dest == UINT32_MAX || dest < base)
            {
                const auto& vertex = model.vertices[index];
                dest = static_cast<uint32_t>(mesh->positions.size());
                mesh->positions.push_back(deformable ? model.restPosition(part, vertex)
                                                     : vertex.position);
            }
            mesh->indices.push_back(dest);
        }

        const auto& world = model.scene.restWorld[part.node];
        for (uint32_t i = 0; i < part.instanceCount; ++i)
        {
            auto transform = deformable ? glm::mat4(1) : world;
            if (part.firstInstance)
                transform *= model.instanceTransforms[part.firstInstance - 1 + i];
            mesh->parts.push_back({first, part.indexCount, transform});
        }
    }
    return mesh->parts.empty() ? nullptr : mesh;
}
