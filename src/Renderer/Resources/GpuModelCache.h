#pragma once

#include "Assets/ImportedModel.h"
#include "Assets/ModelHandle.h"
#include "GpuTextureCache.h"
#include <map>
#include <span>

struct FrameProfile;
struct PreparedInstance;

struct GpuModel
{
    VulkanBuffer vertices;
    VulkanBuffer indices;
    VulkanBuffer geometryData;
    VulkanImage environment;
    VulkanBuffer irradiance;
    std::vector<TextureHandle> textures;
    std::vector<std::pair<TextureSampler, VkSampler>> samplers;
    std::vector<Material> materials;
    std::vector<MeshPrimitive> primitives;
    VkDescriptorPool pool{};
    std::vector<VkDescriptorSet> sets;
    VulkanBuffer standardMaterials;
    VkDescriptorSet materialTable{};
    std::vector<uint8_t> indexedMaterials;
};

class GpuModelCache
{
  public:
    GpuModelCache(VulkanContext& context, GpuTextureCache& textures)
        : context_(context), textures_(textures)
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
    std::mutex mutex_;
    std::map<ModelId, GpuModel> models_;
    std::map<ModelId, GpuModel> retired_;
};
