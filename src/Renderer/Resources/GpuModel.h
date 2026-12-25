#pragma once

#include "Assets/Model/Mesh.h"
#include "Assets/Model/ModelHandle.h"
#include "GpuGeometry.h"
#include "GpuMaterials.h"
#include <map>
#include <mutex>
#include <span>

struct GpuModel
{
    GpuModel() = default;
    GpuModel(const GpuModel&) = delete;
    GpuModel(GpuModel&&) = default;

    GeometryHandle geometry;
    GpuMaterials materials;
    std::vector<MeshPrimitive> primitives;
    VulkanImage environment;
    VulkanBuffer irradiance;
};

struct FrameProfile;
struct PreparedInstance;

class GpuModelCache
{
  public:
    GpuModelCache(VulkanContext& context, GpuTextureCache& textures, GpuGeometryCache& geometry)
        : context_(context), textures_(textures), geometry_(geometry)
    {
    }
    void insert(ModelId id, GpuModel&& model);
    bool release(ModelId id);
    // Only after the previous frame fence has signaled.
    void collectGarbage();
    // Borrowed GPU resources stay valid until the next collection.
    void prepareInstances(std::span<PreparedInstance> instances, FrameProfile& profile);
    void destroy(GpuModel& model);
    void clear();

  private:
    VulkanContext& context_;
    GpuTextureCache& textures_;
    GpuGeometryCache& geometry_;
    std::mutex mutex_;
    std::map<ModelId, GpuModel> models_;
    std::map<ModelId, GpuModel> retired_;
};
