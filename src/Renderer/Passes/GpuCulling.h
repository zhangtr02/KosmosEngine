#pragma once

#include <glm/mat4x4.hpp>
#include <span>
#include <vulkan/vulkan.h>

struct VulkanContext;
struct RenderQueue;
struct FrameProfile;
class FrameResources;

class GpuCulling
{
  public:
    void prepare(VulkanContext& context, FrameResources& resources,
                 VkDescriptorSetLayout frameLayout, RenderQueue& draws, bool hasDepth);
    bool active() const { return count_ != 0; }
    void record(VkCommandBuffer command, VkDescriptorSet frameSet,
                const glm::mat4& viewProjection) const;
    void collect(FrameProfile& profile);
    void destroy(VkDevice device);

  private:
    VkPipelineLayout layout_{};
    VkPipeline pipeline_{}, compactPipeline_{};
    uint32_t batchCount_{}, count_{};
    std::span<const glm::uvec2> groups_;
};
