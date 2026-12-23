#include "Renderer/Renderer.h"
#include "Renderer/ShaderTypes.h"
#include <algorithm>
#include <cmath>
#include <cstring>

void Renderer::ensureStorageBuffer(VulkanBuffer& buffer, VkDeviceSize& capacity, VkDeviceSize bytes,
                                   uint32_t binding, VkMemoryPropertyFlags memory,
                                   VkBufferUsageFlags extraUsage)
{
    if (bytes > capacity)
    {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(context_.physicalDevice, &properties);
        if (bytes > properties.limits.maxStorageBufferRange)
            throw std::runtime_error("Frame data exceeds the device storage buffer limit");
        const auto size = std::min<VkDeviceSize>(std::max(bytes, capacity * 2),
                                                 properties.limits.maxStorageBufferRange);
        auto replacement =
            context_.createBuffer(size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | extraUsage, memory);
        context_.destroyBuffer(buffer);
        buffer = replacement;
        capacity = size;
        const VkDescriptorBufferInfo info{buffer.handle, 0, size};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = frameSet_;
        write.dstBinding = binding;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        write.pBufferInfo = &info;
        vkUpdateDescriptorSets(context_.device, 1, &write, 0, nullptr);
    }
}

void* Renderer::mapStorageBuffer(VulkanBuffer& buffer, VkDeviceSize& capacity, VkDeviceSize bytes,
                                 uint32_t binding, bool hasData)
{
    ensureStorageBuffer(buffer, capacity, bytes, binding,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (!hasData)
        return nullptr;
    void* mapped = nullptr;
    checkVk(vkMapMemory(context_.device, buffer.memory, 0, bytes, 0, &mapped),
            "Map frame storage buffer");
    return mapped;
}

void Renderer::uploadLights(std::span<const GpuLight> lights)
{
    const auto upload = [&]<typename T>(VulkanBuffer& buffer, VkDeviceSize& capacity,
                                        uint32_t binding, std::span<const T> data)
    {
        // Even an empty list needs a valid descriptor for the shared pipeline layout.
        const auto bytes = std::max(sizeof(T), data.size_bytes());
        if (void* mapped = mapStorageBuffer(buffer, capacity, bytes, binding, !data.empty()))
        {
            std::memcpy(mapped, data.data(), data.size_bytes());
            vkUnmapMemory(context_.device, buffer.memory);
        }
    };
    upload(lightBuffer_, lightBufferSize_, 3, lights);
    upload(clusterBuffer_, clusterBufferSize_, 4, clusters_.records());
}

void Renderer::uploadPose(std::span<const PreparedInstance> instances, size_t jointCount,
                          size_t morphCount, size_t materialCount)
{
    const auto upload = [&]<typename T>(VulkanBuffer& buffer, VkDeviceSize& capacity, size_t count,
                                        uint32_t binding, uint32_t PreparedInstance::* offset,
                                        std::span<const T> PreparedInstance::* values)
    {
        auto* mapped = static_cast<std::byte*>(
            mapStorageBuffer(buffer, capacity, count * sizeof(T), binding, count > 1));
        if (!mapped)
            return;
        for (const auto& instance : instances)
            if (const auto first = instance.*offset)
            {
                const auto data = instance.*values;
                std::memcpy(mapped + first * sizeof(T), data.data(), data.size_bytes());
            }
        vkUnmapMemory(context_.device, buffer.memory);
    };
    upload(jointBuffer_, jointBufferSize_, jointCount, 0, &PreparedInstance::jointOffset,
           &PreparedInstance::joints);
    upload(morphWeightBuffer_, morphWeightBufferSize_, morphCount, 1,
           &PreparedInstance::morphOffset, &PreparedInstance::weights);
    auto* mapped = static_cast<std::byte*>(mapStorageBuffer(materialBuffer_, materialBufferSize_,
                                                            materialCount * sizeof(GpuMaterial), 2,
                                                            materialCount > 1));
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
    vkUnmapMemory(context_.device, materialBuffer_.memory);
}
