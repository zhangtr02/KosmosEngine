#include "Assets/Processing/TextureDecoder.h"
#include "Assets/Processing/TextureLoader.h"
#include "Renderer/Lighting/SphericalHarmonics.h"
#include "Renderer/Renderer.h"
#include "Renderer/ShaderTypes.h"
#include "Renderer/Vulkan/TextureUploadBatch.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <span>

namespace
{
VulkanImage uploadTexture(TextureUploadBatch& batch, const TextureSource& source,
                          const TextureData& texture)
{
    VkFormat format = source.srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    if (!source.hasImage())
    {
        const auto fallback = source.flatNormal ? std::array<uint8_t, 4>{128, 128, 255, 255}
                                                : std::array<uint8_t, 4>{255, 255, 255, 255};
        return batch.upload(fallback.data(), {1, 1}, format, fallback.size(), 1);
    }
    const VkExtent2D extent{texture.width, texture.height};
    switch (texture.format)
    {
    case TextureFormat::Bc1:
        format = source.srgb ? VK_FORMAT_BC1_RGBA_SRGB_BLOCK : VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
        break;
    case TextureFormat::Bc3:
        format = source.srgb ? VK_FORMAT_BC3_SRGB_BLOCK : VK_FORMAT_BC3_UNORM_BLOCK;
        break;
    case TextureFormat::Bc4:
        format = VK_FORMAT_BC4_UNORM_BLOCK;
        break;
    case TextureFormat::Bc7:
        format = source.srgb ? VK_FORMAT_BC7_SRGB_BLOCK : VK_FORMAT_BC7_UNORM_BLOCK;
        break;
    case TextureFormat::Bc5:
        format = VK_FORMAT_BC5_UNORM_BLOCK;
        break;
    case TextureFormat::Rgba8:
        break;
    }
    const uint32_t mipLevels = texture.format == TextureFormat::Rgba8
                                   ? std::bit_width(std::max(extent.width, extent.height))
                                   : static_cast<uint32_t>(texture.mipOffsets.size());
    return batch.upload(texture.data.get(), extent, format, texture.bytes, mipLevels,
                        texture.mipOffsets);
}

void uploadTextures(VulkanContext& context, const UploadCommands& upload,
                    std::span<const TextureSource> sources, GpuModel& model, TextureLoader& loader,
                    const ImportProgress& progress)
{
    if (sources.empty())
        return;
    if (!context.bcTextures && std::ranges::any_of(sources,
                                                   [](const auto& source)
                                                   {
                                                       return source.encoding ==
                                                              TextureEncoding::Dds;
                                                   }))
        throw std::runtime_error("DDS textures require Vulkan BC texture support");

    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(context.physicalDevice, &properties);
    const bool fallbackOnly = std::ranges::none_of(sources, &TextureSource::hasImage);
    const VkDeviceSize capacity = fallbackOnly ? 4096 : 16 * 1024 * 1024;
    TextureUploadBatch batch(context, upload.command, upload.fence, capacity);
    model.textures.resize(sources.size());
    loader.load(sources, model.materials, context.bcTextures, properties.limits.maxImageDimension2D,
                progress,
                [&](size_t index, const TextureData& texture)
                {
                    auto& image = model.textures[index];
                    image = uploadTexture(batch, sources[index], texture);
                    model.textureBytes += image.bytes;
                });
    batch.flush();
}
} // namespace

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
        uploadTextures(context_, upload, model.textures, replacement, textures, progress);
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
