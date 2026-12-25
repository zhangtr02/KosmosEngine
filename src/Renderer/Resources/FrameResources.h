#pragma once

#include "Renderer/Vulkan/VulkanContext.h"
#include <array>

struct GpuLight;
struct GpuScene;
struct PreparedInstance;

// Matches the storage bindings in the frame descriptor set.
enum class FrameBinding : uint32_t
{
    Joints,
    MorphWeights,
    Materials,
    Lights,
    Clusters,
    Draws,
    Commands,
    Stats,
    Batches,
    Count
};

struct DynamicBuffer
{
    VulkanBuffer buffer;
    VkDeviceSize capacity{}; // Requested range, excluding Vulkan allocation padding.
    bool mapped{};
};

// One frame in flight. Buffer growth and writes happen after the frame fence.
class FrameResources
{
  public:
    explicit FrameResources(VulkanContext& context) : context_(context) {}
    void initialize();
    void destroy();
    VkDeviceSize bytes() const;
    void uploadScene(const GpuScene& data);
    void uploadLights(std::span<const GpuLight> lights, std::span<const uint32_t> clusters);
    void uploadPose(std::span<const PreparedInstance> instances, size_t jointCount,
                    size_t morphCount, size_t materialCount);

    void* map(FrameBinding binding, VkDeviceSize bytes, bool hasData = true);
    void unmap(FrameBinding binding);
    void ensureCommands(VkDeviceSize bytes);
    VkBuffer commands() const { return buffers_[size_t(FrameBinding::Commands)].buffer.handle; }

    VkDescriptorSet set{};
    VulkanBuffer scene;
    VulkanBuffer emptyGeometry;

  private:
    DynamicBuffer& ensure(FrameBinding binding, VkDeviceSize bytes);
    VulkanContext& context_;
    void* sceneMapped_{};
    std::array<DynamicBuffer, size_t(FrameBinding::Count)> buffers_{};
};
