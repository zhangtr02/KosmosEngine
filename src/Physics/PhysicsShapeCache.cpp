#include "PhysicsShapeCache.h"
#include "Core/JobSystem.h"
#include "Physics/Jolt/JoltMesh.h"
#include "MeshCooker.h"
#include <chrono>
#include <iostream>

PhysicsShapeCache::~PhysicsShapeCache()
{
    if (job_.valid())
        job_.wait();
}

void PhysicsShapeCache::setCacheDirectory(std::filesystem::path directory)
{
    // An in-flight worker owns its old directory. Its result is ignored after a switch.
    cache_ = DerivedDataCache(std::move(directory));
    entries_.clear();
    stats_ = {};
}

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
        if (it == entries_.end())
            return;
        if (result.source == Source::Cooked)
        {
            std::clog << "Cooked physics " << result.triangles << " triangles\n";
            it->second = std::move(result);
            return;
        }
        const bool hit = result.source == Source::Hit;
        if (hit)
            ++stats_.hits;
        else
            ++stats_.misses;
        stats_.buildSeconds += result.buildSeconds;
        std::clog << "Physics DDC " << (hit ? "hit" : "miss")
                  << (result.source == Source::NotStored ? " (write failed)" : "") << ", "
                  << result.triangles << " triangles, " << result.totalSeconds * 1000
                  << " ms total, " << result.buildSeconds * 1000 << " ms cook\n";
        it->second = std::move(result);
    }
    catch (const std::exception& e)
    {
        if (it != entries_.end())
            it->second.error = e.what();
    }
}

const PhysicsShapeCache::Entry* PhysicsShapeCache::request(const ModelHandle& model)
{
    if (const auto* entry = find(model.id))
        return entry->mesh || !entry->error.empty() ? entry : nullptr;
    if (job_.valid())
        return nullptr;

    auto& entry = entries_[model.id];
    if (!model.scene->collisionMesh && model.scene->cookedCollision.empty())
    {
        entry.error = "Model has no collision triangles";
        return &entry;
    }
    try
    {
        initializeJolt();
        building_ = model.id;
        job_ = jobs_.submit(JobSystem::Priority::Background,
                            [source = model.scene->collisionMesh,
                             file = model.scene->cookedCollision, cache = cache_]
                            {
                                return file.empty() ? loadOrCookMesh(*source, cache)
                                                    : loadCookedMesh(file);
                            });
    }
    catch (const std::exception& e)
    {
        entry.error = e.what();
        return &entry;
    }
    return nullptr;
}
