#include "FrameResources.h"
#include "Renderer/RenderQueue.h"
#include "Renderer/ShaderTypes.h"
#include <algorithm>
#include <cmath>
#include <cstring>

void FrameResources::initialize()
{
    scene = context_.createBuffer(sizeof(GpuScene), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                      VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    checkVk(vkMapMemory(context_.device, scene.memory, 0, sizeof(GpuScene), 0, &sceneMapped_),
            "Map scene uniform buffer");
    emptyGeometry = context_.createBuffer(sizeof(glm::vec4), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                          VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
}

void FrameResources::destroy()
{
    if (sceneMapped_)
        vkUnmapMemory(context_.device, scene.memory);
    sceneMapped_ = nullptr;
    context_.destroyBuffer(scene);
    context_.destroyBuffer(emptyGeometry);
    for (auto& slot : buffers_)
    {
        if (slot.mapped)
            vkUnmapMemory(context_.device, slot.buffer.memory);
        context_.destroyBuffer(slot.buffer);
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
    std::memcpy(sceneMapped_, &data, sizeof(data));
}

DynamicBuffer& FrameResources::ensure(FrameBinding binding, VkDeviceSize bytes)
{
    auto& slot = buffers_[size_t(binding)];
    auto& [buffer, capacity, mapped] = slot;
    if (bytes > capacity)
    {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(context_.physicalDevice, &properties);
        if (bytes > properties.limits.maxStorageBufferRange)
            throw std::runtime_error("Frame data exceeds the device storage buffer limit");
        const auto size = std::min<VkDeviceSize>(std::max(bytes, capacity * 2),
                                                 properties.limits.maxStorageBufferRange);
        const bool indirect = binding == FrameBinding::Commands;
        const auto memory =
            indirect ? VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
                     : VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        const auto usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                           (indirect ? VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT : 0);
        auto replacement = context_.createBuffer(size, usage, memory);
        context_.destroyBuffer(buffer);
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

void* FrameResources::map(FrameBinding binding, VkDeviceSize bytes, bool hasData)
{
    auto& slot = ensure(binding, bytes);
    if (!hasData)
        return nullptr;
    void* mapped = nullptr;
    checkVk(vkMapMemory(context_.device, slot.buffer.memory, 0, bytes, 0, &mapped),
            "Map frame storage buffer");
    slot.mapped = true;
    return mapped;
}

void FrameResources::unmap(FrameBinding binding)
{
    auto& slot = buffers_[size_t(binding)];
    vkUnmapMemory(context_.device, slot.buffer.memory);
    slot.mapped = false;
}

void FrameResources::uploadLights(std::span<const GpuLight> lights,
                                  std::span<const uint32_t> clusters)
{
    const auto upload = [&]<typename T>(FrameBinding binding, std::span<const T> data)
    {
        // Even an empty list needs a valid descriptor for the shared pipeline layout.
        const auto bytes = std::max(sizeof(T), data.size_bytes());
        if (void* mapped = map(binding, bytes, !data.empty()))
        {
            std::memcpy(mapped, data.data(), data.size_bytes());
            unmap(binding);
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
        auto* mapped = static_cast<std::byte*>(map(binding, count * sizeof(T), count > 1));
        if (!mapped)
            return;
        for (const auto& instance : instances)
            if (const auto first = instance.*offset)
            {
                const auto data = instance.*values;
                std::memcpy(mapped + first * sizeof(T), data.data(), data.size_bytes());
            }
        unmap(binding);
    };
    upload(FrameBinding::Joints, jointCount, &PreparedInstance::jointOffset,
           &PreparedInstance::joints);
    upload(FrameBinding::MorphWeights, morphCount, &PreparedInstance::morphOffset,
           &PreparedInstance::weights);
    auto* mapped = static_cast<std::byte*>(
        map(FrameBinding::Materials, materialCount * sizeof(GpuMaterial), materialCount > 1));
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
    unmap(FrameBinding::Materials);
}
