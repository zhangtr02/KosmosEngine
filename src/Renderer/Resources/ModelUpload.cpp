#include "Assets/Processing/TextureDecoder.h"
#include "Assets/Processing/TextureLoader.h"
#include "Renderer/Lighting/SphericalHarmonics.h"
#include "Renderer/Renderer.h"
#include "Renderer/ShaderTypes.h"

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
    try
    {
        replacement.geometry = geometry_.acquire(upload, model, progress);
        // Primitives belong to this model even when the packed buffer was already resident.
        if (replacement.geometry->instanceBase)
            for (auto& primitive : model.primitives)
                if (primitive.firstInstance)
                    primitive.firstInstance += replacement.geometry->instanceBase;
        replacement.primitives = std::move(model.primitives);
        auto& materials = replacement.materials;
        materials.definitions = std::move(model.materials);
        materials.textures =
            textures_.upload(upload, model.textures, materials.definitions, textures, progress);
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
