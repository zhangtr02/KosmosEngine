#pragma once

#include "Renderer/Vulkan/VulkanAllocator.h"
#include <optional>

class FrameContext;
class GeometryPass;
struct RenderQueue;

class PickingPass
{
  public:
    void prepare(VulkanAllocator& allocator, const RenderQueue& draws);
    void record(VkCommandBuffer command, const GeometryPass& geometry, VkExtent2D extent,
                const RenderQueue& draws, VkImageView idsView, VkImageView depthView) const;
    void readback(VkCommandBuffer command, VkImage ids, VkOffset2D pixel);
    std::optional<uint32_t> takeResult(const FrameContext& frame);
    void reset() { pending_ = false; }
    void destroy(VulkanAllocator& allocator) { allocator.destroyBuffer(readback_); }

  private:
    VulkanBuffer readback_;
    bool pending_ = false;
};
