#include "GpuMaterials.h"
#include "Assets/Model/ModelScene.h"
#include "GpuSampler.h"
#include "Renderer/ShaderTypes.h"
#include <algorithm>
#include <map>

void GpuMaterials::createTable(VulkanContext& context, GpuSamplerCache& samplers,
                               VkDescriptorSetLayout layout, const ModelScene& scene,
                               const UploadCommands& upload)
{
    // Keep the original material index so the same MeshPrimitive works with either binding path.
    const auto bytes = definitions.size() * sizeof(GpuStandardMaterial);
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(context.physicalDevice, &properties);
    if (bytes > properties.limits.maxStorageBufferRange)
        return;

    std::vector<uint8_t> eligible(definitions.size());
    for (size_t i = 0; i < eligible.size(); ++i)
    {
        const auto& m = definitions[i];
        eligible[i] = m.alphaMode == AlphaMode::Opaque && !m.gpuIndex && !m.animatedUv;
    }
    // A base color track can animate a standard material without an extension buffer.
    for (const auto& clip : scene.clips)
        for (const auto& track : clip.tracks)
            if (track.binding.target == AnimationTarget::BaseColor)
                eligible[track.binding.index] = false;

    std::vector<GpuStandardMaterial> materials(eligible.size());
    std::vector<VkDescriptorImageInfo> images;
    for (size_t i = 0; i < eligible.size(); ++i)
    {
        if (!eligible[i])
            continue;
        const auto& m = definitions[i];
        auto& gpu = materials[i];
        gpu.baseColorFactor = m.baseColorFactor;
        gpu.materialParams = {m.normalScale, m.metallicFactor, m.roughnessFactor,
                              m.occlusionStrength};
        gpu.emissiveFactor = glm::vec4(m.emissiveFactor * m.emissiveStrength, 0.0f);
        gpu.flags = bindings_[i].flags & (unlitFlag | bc5NormalFlag);
        for (size_t slot = 0; slot < BaseTextureCount; ++slot)
        {
            const auto& texture = m.textures[slot];
            const auto view = textures[texture.image]->view;
            const auto sampler = samplers.get(texture.sampler);
            const auto entry =
                std::ranges::find_if(images,
                                     [&](const auto& image)
                                     {
                                         return image.imageView == view && image.sampler == sampler;
                                     });
            gpu.textures[slot] = static_cast<uint32_t>(entry - images.begin());
            if (entry == images.end())
            {
                if (images.size() == textureTableSize)
                    return; // Keep the per-material sets for the entire model.
                images.push_back({sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
            }
        }
    }
    if (images.empty())
        return;

    // Populate all slots so the device needs neither partial binding nor update-after-bind.
    images.resize(textureTableSize, images.front());
    parameters =
        context.uploadBuffer(materials.data(), bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, upload);
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = pool_;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &layout;
    checkVk(vkAllocateDescriptorSets(context.device, &allocate, &table), "Allocate material table");
    const VkDescriptorBufferInfo buffer{parameters.handle, 0, bytes};
    const VkWriteDescriptorSet writes[] = {
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, table, 0, 0, 1,
         VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &buffer, nullptr},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, table, 1, 0, textureTableSize,
         VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, images.data(), nullptr, nullptr}};
    vkUpdateDescriptorSets(context.device, 2, writes, 0, nullptr);
    indexed = std::move(eligible);
}

void GpuMaterials::createDescriptors(VulkanContext& context, GpuSamplerCache& samplers,
                                     const MaterialResources& resources, const ModelScene& scene,
                                     const UploadCommands& upload)
{
    if (definitions.empty())
        return;

    // Only image views and samplers vary within this model. Scalar parameters, animation
    // and pipeline state remain indexed by the original material, even on the direct path.
    using Bindings = std::array<std::pair<VkImageView, VkSampler>, MaterialTextureCount>;
    std::map<Bindings, uint32_t> bindings;
    bindings_.reserve(definitions.size());
    for (const auto& material : definitions)
    {
        Bindings key;
        for (size_t slot = 0; slot < key.size(); ++slot)
        {
            const auto& texture = material.textures[slot];
            key[slot] = {textures[texture.image]->view, samplers.get(texture.sampler)};
        }
        const auto entry = bindings.try_emplace(key, static_cast<uint32_t>(bindings.size()));
        // Texture formats and shading model are fixed at upload, even for animated materials.
        const auto bc5 = [&](size_t slot)
        {
            return textures[material.textures[slot].image]->format == VK_FORMAT_BC5_UNORM_BLOCK;
        };
        const uint32_t flags = (material.unlit ? unlitFlag : 0) |
                               (bc5(NormalSlot) ? bc5NormalFlag : 0) |
                               (bc5(ClearcoatNormalSlot) ? bc5CoatNormalFlag : 0);
        bindings_.push_back({entry.first->second, flags});
    }

    const auto count = static_cast<uint32_t>(bindings.size());
    const std::array<VkDescriptorPoolSize, 3> sizes{{
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
         count * materialSamplerCount + (context.bindless ? textureTableSize : 0)},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, count},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, count + context.bindless},
    }};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = count + context.bindless;
    pool.poolSizeCount = static_cast<uint32_t>(sizes.size());
    pool.pPoolSizes = sizes.data();
    checkVk(vkCreateDescriptorPool(context.device, &pool, nullptr, &pool_), "Create material pool");
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = pool_;
    allocate.descriptorSetCount = count;
    const std::vector<VkDescriptorSetLayout> layouts(count, resources.layout);
    allocate.pSetLayouts = layouts.data();
    sets_.resize(count);
    checkVk(vkAllocateDescriptorSets(context.device, &allocate, sets_.data()),
            "Allocate material descriptor sets");

    for (const auto& [key, index] : bindings)
    {
        std::array<VkDescriptorImageInfo, MaterialTextureCount> materialImages;
        for (size_t slot = 0; slot < key.size(); ++slot)
        {
            const auto& [view, sampler] = key[slot];
            materialImages[slot] = {sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        }
        std::array<const VkDescriptorImageInfo*, materialBindingCount> images{
            &materialImages[BaseColorSlot],
            nullptr,
            &materialImages[NormalSlot],
            &materialImages[MetallicRoughnessSlot],
            &resources.sheen,
            nullptr,
            &resources.prefiltered,
            &resources.brdf,
            &materialImages[OcclusionSlot],
            &resources.shadow,
            &materialImages[EmissiveSlot],
            &resources.pointShadow,
            &resources.spotShadow};
        for (uint32_t binding = advancedTextureBase; binding < materialBindingCount; ++binding)
            images[binding] = &materialImages[BaseTextureCount + binding - advancedTextureBase];
        std::array<VkWriteDescriptorSet, materialBindingCount - 1> writes{};
        uint32_t written = 0;
        for (uint32_t binding = 0; binding < images.size(); ++binding)
        {
            if (binding == 1) // Scene uniforms live in the frame set.
                continue;
            auto& write = writes[written++];
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = sets_[index];
            write.dstBinding = binding;
            write.descriptorCount = 1;
            write.pImageInfo = images[binding];
            write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            if (binding == 5)
            {
                write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
                write.pBufferInfo = &resources.irradiance;
            }
            else if (binding == 13)
            {
                write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                write.pBufferInfo = &resources.geometry;
            }
        }
        vkUpdateDescriptorSets(context.device, static_cast<uint32_t>(writes.size()), writes.data(),
                               0, nullptr);
    }
    if (context.bindless)
        createTable(context, samplers, resources.tableLayout, scene, upload);
}

void GpuMaterials::destroy(VulkanContext& context, GpuTextureCache& cache)
{
    vkDestroyDescriptorPool(context.device, pool_, nullptr);
    context.allocator.destroyBuffer(parameters);
    cache.release(textures);
}
