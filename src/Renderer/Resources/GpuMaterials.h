#pragma once

#include "GpuTexture.h"

class GpuSamplerCache;
struct ModelScene;

// All sets of a model use the same geometry, lighting and shadow bindings.
struct MaterialResources
{
    VkDescriptorSetLayout layout, tableLayout;
    VkDescriptorBufferInfo geometry, irradiance;
    VkDescriptorImageInfo prefiltered, sheen, brdf, shadow, pointShadow, spotShadow;
};

struct GpuMaterials
{
    std::vector<Material> definitions;
    std::vector<TextureHandle> textures;
    VulkanBuffer parameters;
    VkDescriptorSet table{};
    std::vector<uint8_t> indexed;

    void createDescriptors(VulkanContext& context, GpuSamplerCache& samplers,
                           const MaterialResources& resources, const ModelScene& scene,
                           const UploadCommands& upload);
    void destroy(VulkanContext& context, GpuTextureCache& cache);
    VkDescriptorSet descriptor(uint32_t material) const { return sets_[bindings_[material].set]; }
    uint32_t flags(uint32_t material) const { return bindings_[material].flags; }
    size_t descriptorCount() const { return sets_.size(); }

  private:
    void createTable(VulkanContext& context, GpuSamplerCache& samplers,
                     VkDescriptorSetLayout layout, const ModelScene& scene,
                     const UploadCommands& upload);
    VkDescriptorPool pool_{};
    std::vector<VkDescriptorSet> sets_;
    struct Binding
    {
        uint32_t set;
        uint32_t flags;
    };
    std::vector<Binding> bindings_;
};
