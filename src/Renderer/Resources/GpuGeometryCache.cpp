#include "GpuGeometryCache.h"

GeometryHandle GpuGeometryCache::acquire(const UploadCommands& upload, ImportedModel& model,
                                         const ImportProgress& progress)
{
    model.prepareGeometryKey();
    {
        std::lock_guard lock(mutex_);
        if (auto it = entries_.find(model.geometryKey); it != entries_.end())
        {
            dirty_ = true;
            return it->second;
        }
    }

    // Never hold the cache lock while waiting for transfers on the graphics queue.
    auto geometry = std::make_shared<GpuGeometry>();
    try
    {
        geometry->upload(context_, upload, model, progress);
        std::lock_guard lock(mutex_);
        auto [it, inserted] = entries_.try_emplace(model.geometryKey, std::move(geometry));
        if (!inserted)
            geometry->destroy(context_);
        dirty_ = true;
        return it->second;
    }
    catch (...)
    {
        geometry->destroy(context_);
        throw;
    }
}

void GpuGeometryCache::release(GeometryHandle& geometry)
{
    std::lock_guard lock(mutex_);
    geometry.reset();
    dirty_ = true;
}

GpuGeometryCache::Stats GpuGeometryCache::collectGarbage()
{
    std::lock_guard lock(mutex_);
    if (!dirty_)
        return stats_;

    stats_ = {};
    std::erase_if(entries_,
                  [&](const auto& entry)
                  {
                      const auto& geometry = entry.second;
                      const auto references = geometry.use_count() - 1;
                      if (!references)
                      {
                          geometry->destroy(context_);
                          return true;
                      }
                      stats_.references += references;
                      stats_.bytes += geometry->bytes();
                      stats_.savedBytes += geometry->bytes() * (references - 1);
                      return false;
                  });
    stats_.count = entries_.size();
    dirty_ = false;
    return stats_;
}
