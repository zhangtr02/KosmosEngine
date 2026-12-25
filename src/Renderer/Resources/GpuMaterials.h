#pragma once

#include "GpuTexture.h"

class GpuSamplerCache;
struct ModelScene;

// All sets of a model use the same scene, geometry, lighting and shadow bindings.
struct MaterialResources
{
    VkDescriptorSetLayout layout, tableLayout;
    VkDescriptorBufferInfo scene, geometry, irradiance;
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
    VkDescriptorSet descriptor(uint32_t material) const { return sets_[bindingIndices_[material]]; }
    size_t descriptorCount() const { return sets_.size(); }

  private:
    void createTable(VulkanContext& context, GpuSamplerCache& samplers,
                     VkDescriptorSetLayout layout, const ModelScene& scene,
                     const UploadCommands& upload);
    VkDescriptorPool pool_{};
    std::vector<VkDescriptorSet> sets_;
    std::vector<uint32_t> bindingIndices_;
};
