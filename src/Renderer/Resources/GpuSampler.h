#pragma once

#include "Assets/Model/Material.h"
#include "Renderer/Vulkan/VulkanContext.h"
#include <vector>

// Material sampler states are bounded and live until all model descriptors are gone.
class GpuSamplerCache
{
  public:
    explicit GpuSamplerCache(VulkanContext& context) : context_(context) {}
    void initialize();
    VkSampler get(const TextureSampler& state);
    size_t size() const;
    void destroy();

  private:
    VkSampler create(const TextureSampler& state) const;
    VulkanContext& context_;
    VkSampler defaultSampler_{};
    mutable std::mutex mutex_;
    std::vector<std::pair<TextureSampler, VkSampler>> custom_;
};
