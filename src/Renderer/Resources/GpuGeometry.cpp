#include "GpuGeometry.h"
#include <cstring>

void GpuGeometry::upload(VulkanContext& context, const UploadCommands& upload, ImportedModel& model,
                         const ImportProgress& progress)
{
    const size_t morphBytes = model.morphDeltas.size() * sizeof(MorphDelta);
    const size_t uvBytes = model.advancedUvs.size() * sizeof(glm::vec4);
    static_assert(sizeof(glm::mat4) == 4 * sizeof(glm::vec4));
    constexpr size_t matrixSize = sizeof(glm::mat4);
    const size_t instanceBytes = model.instanceTransforms.size() * matrixSize;
    const size_t geometryBytes = morphBytes + uvBytes;
    const size_t instanceOffset = (geometryBytes + matrixSize - 1) / matrixSize * matrixSize;
    const size_t bytes = instanceBytes ? instanceOffset + instanceBytes : geometryBytes;
    if (bytes != 0)
    {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(context.physicalDevice, &properties);
        if (bytes > properties.limits.maxStorageBufferRange)
            throw std::runtime_error("Geometry data exceeds the device storage buffer limit");
        if (uvBytes || instanceBytes)
        {
            std::vector<std::byte> payload(bytes);
            if (morphBytes)
                std::memcpy(payload.data(), model.morphDeltas.data(), morphBytes);
            if (uvBytes)
            {
                std::memcpy(payload.data() + morphBytes, model.advancedUvs.data(), uvBytes);
                for (auto& vertex : model.vertices)
                    if (vertex.advancedUv)
                        vertex.advancedUv += static_cast<uint32_t>(morphBytes / sizeof(glm::vec4));
            }
            if (instanceBytes)
            {
                std::memcpy(payload.data() + instanceOffset, model.instanceTransforms.data(),
                            instanceBytes);
                for (auto& primitive : model.primitives)
                    if (primitive.firstInstance)
                        primitive.firstInstance +=
                            static_cast<uint32_t>(instanceOffset / matrixSize);
            }
            data = context.uploadBuffer(payload.data(), bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                        upload);
        }
        else
            data = context.uploadBuffer(model.morphDeltas.data(), bytes,
                                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, upload);
    }
    vertices = context.uploadBuffer(model.vertices.data(), model.vertices.size() * sizeof(Vertex),
                                    VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, upload);
    if (progress)
        progress(ImportStage::UploadingGeometry);
    indices = context.uploadBuffer(model.indices.data(), model.indices.size() * sizeof(uint32_t),
                                   VK_BUFFER_USAGE_INDEX_BUFFER_BIT, upload);
}

void GpuGeometry::destroy(VulkanContext& context)
{
    context.destroyBuffer(data);
    context.destroyBuffer(indices);
    context.destroyBuffer(vertices);
}
