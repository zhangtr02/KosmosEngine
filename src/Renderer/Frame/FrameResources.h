#pragma once

#include "Renderer/Vulkan/VulkanContext.h"
#include <array>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <span>

struct GpuLight;
struct GpuScene;
struct PreparedInstance;
struct PreviousInstance;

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
};

// Descriptors that can change between submissions, including all screen-space inputs.
struct FrameDescriptors
{
    VkDescriptorPool pool{};
    VkDescriptorSet postprocess{}, ssr{}, taa{}, hiZ{}, screen{};
    std::array<VkDescriptorSet, 2> transmission{};
    std::array<VkDescriptorSet, 3> bloom{}, ssao{};
};

// Buffer growth and writes happen only after this slot's fence.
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
                    size_t morphCount, size_t materialCount,
                    std::span<const PreviousInstance> previous,
                    std::span<const glm::mat4> previousModels);

    void* mappedData(FrameBinding binding, VkDeviceSize bytes, bool hasData = true);
    void ensureCommands(VkDeviceSize bytes);
    VkBuffer commands() const { return buffers_[size_t(FrameBinding::Commands)].buffer.handle; }

    VkDescriptorSet set{};
    VulkanBuffer scene;
    FrameDescriptors descriptors;
    VulkanBuffer exposureReadback;
    std::span<const glm::uvec2> cullingStats;

  private:
    DynamicBuffer& ensure(FrameBinding binding, VkDeviceSize bytes);
    VulkanContext& context_;
    std::array<DynamicBuffer, size_t(FrameBinding::Count)> buffers_{};
};
