#include "Assets/Processing/TextureDecoder.h"
#include "Assets/Processing/TextureLoader.h"
#include "Renderer/Lighting/SphericalHarmonics.h"
#include "Renderer/Renderer.h"
#include "Renderer/ShaderTypes.h"
#include <cstring>

void Renderer::uploadModel(ModelId id, ImportedModel& model, TextureLoader& textures,
                           const ImportProgress& progress)
{
    if (progress)
        progress(ImportStage::UploadingGeometry);
    UploadCommands upload{context_.device};
    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.flags =
        VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool.queueFamilyIndex = context_.graphicsFamily;
    checkVk(vkCreateCommandPool(context_.device, &pool, nullptr, &upload.pool),
            "Create model upload pool");
    VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocate.commandPool = upload.pool;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = 1;
    checkVk(vkAllocateCommandBuffers(context_.device, &allocate, &upload.command),
            "Allocate model upload commands");
    const VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    checkVk(vkCreateFence(context_.device, &fence, nullptr, &upload.fence),
            "Create model upload fence");

    GpuModel replacement;
    replacement.materials = std::move(model.materials);
    replacement.primitives = std::move(model.primitives);
    try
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
            vkGetPhysicalDeviceProperties(context_.physicalDevice, &properties);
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
                            vertex.advancedUv +=
                                static_cast<uint32_t>(morphBytes / sizeof(glm::vec4));
                }
                if (instanceBytes)
                {
                    std::memcpy(payload.data() + instanceOffset, model.instanceTransforms.data(),
                                instanceBytes);
                    for (auto& primitive : replacement.primitives)
                        if (primitive.firstInstance)
                            primitive.firstInstance +=
                                static_cast<uint32_t>(instanceOffset / matrixSize);
                }
                replacement.geometryData = context_.uploadBuffer(
                    payload.data(), bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, upload);
            }
            else
                replacement.geometryData = context_.uploadBuffer(
                    model.morphDeltas.data(), bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, upload);
        }
        replacement.vertices =
            context_.uploadBuffer(model.vertices.data(), model.vertices.size() * sizeof(Vertex),
                                  VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, upload);
        if (progress)
            progress(ImportStage::UploadingGeometry);
        replacement.indices =
            context_.uploadBuffer(model.indices.data(), model.indices.size() * sizeof(uint32_t),
                                  VK_BUFFER_USAGE_INDEX_BUFFER_BIT, upload);
        replacement.textures =
            textures_.upload(upload, model.textures, replacement.materials, textures, progress);
        if (model.environment)
        {
            if (progress)
                progress(ImportStage::UploadingTextures);
            VkPhysicalDeviceProperties properties;
            vkGetPhysicalDeviceProperties(context_.physicalDevice, &properties);
            const auto environment =
                decodeEnvironment(*model.environment, properties.limits.maxImageDimension2D);
            constexpr auto format = VK_FORMAT_R32G32B32A32_SFLOAT;
            replacement.environment = context_.uploadImage(
                environment.radiance.data(), {environment.width, environment.height}, format,
                environment.radiance.size() * sizeof(glm::vec4),
                static_cast<uint32_t>(environment.mipOffsets.size()), upload.command, upload.fence,
                environment.mipOffsets);
            replacement.irradiance =
                createIrradianceBuffer(IrradianceSH::fromGltf(*model.environment));
        }
        if (progress)
            progress(ImportStage::Finalizing);
        createModelDescriptors(replacement, model.scene, upload);
        if (progress)
            progress(ImportStage::Finalizing);
        models_.insert(id, std::move(replacement));
    }
    catch (...)
    {
        models_.destroy(replacement);
        throw;
    }
}
