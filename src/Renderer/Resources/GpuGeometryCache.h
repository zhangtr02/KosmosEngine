#pragma once

#include "GpuGeometry.h"
#include <map>
#include <memory>

using GeometryHandle = std::shared_ptr<const GpuGeometry>;

class GpuGeometryCache
{
  public:
    struct Stats
    {
        size_t count{}, references{};
        VkDeviceSize bytes{}, savedBytes{};
    };

    explicit GpuGeometryCache(VulkanContext& context) : context_(context) {}
    GeometryHandle acquire(const UploadCommands& upload, ImportedModel& model,
                           const ImportProgress& progress);
    void release(GeometryHandle& geometry);
    // Call after the frame fence and after retiring model descriptors.
    Stats collectGarbage();

  private:
    VulkanContext& context_;
    std::mutex mutex_;
    std::map<CacheKey::Hash, std::shared_ptr<GpuGeometry>> entries_;
    bool dirty_ = false;
    Stats stats_;
};
