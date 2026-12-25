#pragma once

#include "Assets/ImportedModel.h"
#include "Renderer/Vulkan/VulkanContext.h"

// One immutable set of buffers shared by all instances of a model.
struct GpuGeometry
{
    VulkanBuffer vertices;
    VulkanBuffer indices;
    VulkanBuffer data; // Morph deltas, extra UVs and instance transforms.

    void upload(VulkanContext& context, const UploadCommands& upload, ImportedModel& model,
                const ImportProgress& progress);
    void destroy(VulkanContext& context);
    VkDeviceSize bytes() const { return vertices.bytes + indices.bytes + data.bytes; }
};
