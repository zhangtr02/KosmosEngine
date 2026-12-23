#include "PhysicsShapeCache.h"
#include "Assets/CollisionMesh.h"
#include "JoltMesh.h"
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <chrono>
#include <stdexcept>

namespace
{
JPH::TriangleList collectTriangles(const CollisionMesh& mesh)
{
    size_t count = 0;
    for (const auto& part : mesh.parts)
        count += part.indexCount / 3;

    JPH::TriangleList faces;
    faces.reserve(count);
    for (const auto& part : mesh.parts)
    {
        const bool mirrored = glm::determinant(glm::mat3(part.transform)) < 0;
        const auto point = [&](uint32_t index)
        {
            const auto p = part.transform * glm::vec4(mesh.positions[mesh.indices[index]], 1);
            return JPH::Float3(p.x, p.y, p.z);
        };
        for (uint32_t i = part.firstIndex; i < part.firstIndex + part.indexCount; i += 3)
            faces.emplace_back(point(i), point(i + (mirrored ? 2 : 1)),
                               point(i + (mirrored ? 1 : 2)));
    }

    return faces;
}

PhysicsShapeCache::Entry cook(const CollisionMesh& mesh)
{
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    // Weld positions across UV, normal and material seams before computing active edges.
    JPH::MeshShapeSettings settings(collectTriangles(mesh));
    if (settings.mIndexedTriangles.empty())
        throw std::runtime_error("Mesh contains no valid collision triangles");
    const auto result = settings.Create();
    if (result.HasError())
        throw std::runtime_error(result.GetError().c_str());
    auto meshShape = std::make_shared<PhysicsMesh>();
    meshShape->shape = result.Get();
    const auto stats = meshShape->shape->GetStats();
    return {meshShape, stats.mNumTriangles, stats.mSizeBytes,
            std::chrono::duration<double>(Clock::now() - start).count()};
}
} // namespace

const PhysicsShapeCache::Entry* PhysicsShapeCache::find(ModelId id) const
{
    const auto it = entries_.find(id);
    return it == entries_.end() ? nullptr : &it->second;
}

void PhysicsShapeCache::poll()
{
    if (!job_.valid() || job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;

    // The asset may have been unloaded while Jolt was building its BVH.
    const auto it = entries_.find(building_);
    try
    {
        auto result = job_.get();
        if (it != entries_.end())
            it->second = std::move(result);
    }
    catch (const std::exception& e)
    {
        if (it != entries_.end())
            it->second.error = e.what();
    }
}

bool PhysicsShapeCache::request(const ModelHandle& model)
{
    if (const auto* entry = find(model.id))
        return entry->mesh || !entry->error.empty();
    if (job_.valid())
        return false;

    auto& entry = entries_[model.id];
    if (!model.scene->collisionMesh)
    {
        entry.error = "Model has no collision triangles";
        return true;
    }
    try
    {
        initializeJolt();
        building_ = model.id;
        job_ = std::async(std::launch::async,
                          [source = model.scene->collisionMesh]
                          {
                              return cook(*source);
                          });
    }
    catch (const std::exception& e)
    {
        entry.error = e.what();
    }
    return false;
}
