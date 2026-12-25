#pragma once

#include "Assets/ImportProgress.h"
#include "Assets/Model/ImportedModel.h"
#include "Renderer/Vulkan/VulkanContext.h"
#include <map>
#include <memory>
#include <mutex>

// One immutable set of buffers shared across models with identical geometry.
struct GpuGeometry
{
    VulkanBuffer vertices;
    VulkanBuffer indices;
    VulkanBuffer data; // Morph deltas, extra UVs and instance transforms.

    uint32_t instanceBase{}; // Matrix offset after morph and UV data.

    void upload(VulkanContext& context, const UploadCommands& upload, ImportedModel& model,
                const ImportProgress& progress);
    void destroy(VulkanContext& context);
    VkDeviceSize bytes() const { return vertices.bytes + indices.bytes + data.bytes; }
};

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
