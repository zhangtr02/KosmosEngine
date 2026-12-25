#pragma once

#include "Assets/ImportedModel.h"
#include "Renderer/Vulkan/VulkanContext.h"

// One immutable set of buffers shared across models with identical geometry.
struct GpuGeometry
{
    VulkanBuffer vertices;
    VulkanBuffer indices;
    VulkanBuffer data; // Morph deltas, extra UVs and instance transforms.

    uint32_t instanceBase{}; // Matrix offset after morph and UV data.

    void upload(VulkanContext& context, const UploadCommands& upload, ImportedModel& model,
                const ImportProgress& progress);
    void destroy(VulkanContext& context);
    VkDeviceSize bytes() const { return vertices.bytes + indices.bytes + data.bytes; }
};
