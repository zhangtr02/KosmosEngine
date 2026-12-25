#include "FrameResources.h"
#include "Renderer/Scene/RenderQueue.h"
#include "Renderer/ShaderTypes.h"
#include <algorithm>
#include <cmath>
#include <cstring>

void FrameResources::initialize()
{
    scene = context_.allocator.createBuffer(sizeof(GpuScene), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                            BufferMemory::Upload);
    emptyGeometry = context_.allocator.createBuffer(
        sizeof(glm::vec4), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, BufferMemory::Device);
}

void FrameResources::destroy()
{
    context_.allocator.destroyBuffer(scene);
    context_.allocator.destroyBuffer(emptyGeometry);
    for (auto& slot : buffers_)
    {
        context_.allocator.destroyBuffer(slot.buffer);
        slot = {};
    }
}

VkDeviceSize FrameResources::bytes() const
{
    VkDeviceSize total = scene.bytes + emptyGeometry.bytes;
    for (const auto& slot : buffers_)
        total += slot.buffer.bytes;
    return total;
}

void FrameResources::uploadScene(const GpuScene& data)
{
    std::memcpy(scene.mapped, &data, sizeof(data));
}

DynamicBuffer& FrameResources::ensure(FrameBinding binding, VkDeviceSize bytes)
{
    auto& slot = buffers_[size_t(binding)];
    auto& [buffer, capacity] = slot;
    if (bytes > capacity)
    {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(context_.physicalDevice, &properties);
        if (bytes > properties.limits.maxStorageBufferRange)
            throw std::runtime_error("Frame data exceeds the device storage buffer limit");
        const auto size = std::min<VkDeviceSize>(std::max(bytes, capacity * 2),
                                                 properties.limits.maxStorageBufferRange);
        const bool indirect = binding == FrameBinding::Commands;
        const auto memory = indirect                         ? BufferMemory::Device
                            : binding == FrameBinding::Stats ? BufferMemory::Readback
                                                             : BufferMemory::Upload;
        const auto usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                           (indirect ? VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT : 0);
        auto replacement = context_.allocator.createBuffer(size, usage, memory);
        context_.allocator.destroyBuffer(buffer);
        buffer = replacement;
        capacity = size;
        const VkDescriptorBufferInfo info{buffer.handle, 0, size};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set;
        write.dstBinding = static_cast<uint32_t>(binding);
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        write.pBufferInfo = &info;
        vkUpdateDescriptorSets(context_.device, 1, &write, 0, nullptr);
    }
    return slot;
}

void FrameResources::ensureCommands(VkDeviceSize bytes) { ensure(FrameBinding::Commands, bytes); }

void* FrameResources::mappedData(FrameBinding binding, VkDeviceSize bytes, bool hasData)
{
    auto& slot = ensure(binding, bytes);
    return hasData ? slot.buffer.mapped : nullptr;
}

void FrameResources::uploadLights(std::span<const GpuLight> lights,
                                  std::span<const uint32_t> clusters)
{
    const auto upload = [&]<typename T>(FrameBinding binding, std::span<const T> data)
    {
        // Even an empty list needs a valid descriptor for the shared pipeline layout.
        const auto bytes = std::max(sizeof(T), data.size_bytes());
        if (void* mapped = mappedData(binding, bytes, !data.empty()))
        {
            std::memcpy(mapped, data.data(), data.size_bytes());
        }
    };
    upload(FrameBinding::Lights, lights);
    upload(FrameBinding::Clusters, clusters);
}

void FrameResources::uploadPose(std::span<const PreparedInstance> instances, size_t jointCount,
                                size_t morphCount, size_t materialCount)
{
    const auto upload = [&]<typename T>(FrameBinding binding, size_t count,
                                        uint32_t PreparedInstance::* offset,
                                        std::span<const T> PreparedInstance::* values)
    {
        auto* mapped = static_cast<std::byte*>(mappedData(binding, count * sizeof(T), count > 1));
        if (!mapped)
            return;
        for (const auto& instance : instances)
            if (const auto first = instance.*offset)
            {
                const auto data = instance.*values;
                std::memcpy(mapped + first * sizeof(T), data.data(), data.size_bytes());
            }
    };
    upload(FrameBinding::Joints, jointCount, &PreparedInstance::jointOffset,
           &PreparedInstance::joints);
    upload(FrameBinding::MorphWeights, morphCount, &PreparedInstance::morphOffset,
           &PreparedInstance::weights);
    auto* mapped = static_cast<std::byte*>(mappedData(
        FrameBinding::Materials, materialCount * sizeof(GpuMaterial), materialCount > 1));
    if (!mapped)
        return;
    for (const auto& instance : instances)
        for (const auto& material : instance.materials)
            if (material.gpuIndex)
            {
                GpuMaterial gpu{};
                gpu.advanced = material.advanced;
                if (material.animatedUv)
                    for (size_t slot = 0; slot < gpu.uv.size(); ++slot)
                    {
                        const auto& uv = material.uv[slot];
                        const float c = std::cos(uv.rotation), s = std::sin(uv.rotation);
                        gpu.uv[slot] = {
                            {c * uv.scale.x, -s * uv.scale.x, s * uv.scale.y, c * uv.scale.y},
                            glm::vec4(uv.offset, 0.0f, 0.0f)};
                    }
                const size_t index = instance.materialOffset + material.gpuIndex;
                std::memcpy(mapped + index * sizeof(gpu), &gpu, sizeof(gpu));
            }
}
