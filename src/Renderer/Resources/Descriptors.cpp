#include "Renderer/Lighting/SphericalHarmonics.h"
#include "Renderer/Renderer.h"
#include "Renderer/ShaderTypes.h"
#include <algorithm>
#include <cfloat>

void Renderer::createDescriptors()
{
    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
    sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW =
        VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampler.maxLod = VK_LOD_CLAMP_NONE;
    checkVk(vkCreateSampler(context_.device, &sampler, nullptr, &sampler_), "Create sampler");
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW =
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.maxLod = 0.0f;
    checkVk(vkCreateSampler(context_.device, &sampler, nullptr, &clampSampler_),
            "Create clamp sampler");
    sampler.maxLod = VK_LOD_CLAMP_NONE;
    checkVk(vkCreateSampler(context_.device, &sampler, nullptr, &linearMipSampler_),
            "Create linear mip sampler");
    sceneBuffer_ = context_.createBuffer(sizeof(GpuScene), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                             VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    checkVk(
        vkMapMemory(context_.device, sceneBuffer_.memory, 0, sizeof(GpuScene), 0, &sceneMapped_),
        "Map scene uniform buffer");
    emptyGeometryBuffer_ = context_.createBuffer(
        sizeof(glm::vec4), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    std::array<VkDescriptorSetLayoutBinding, materialBindingCount> bindings{{
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
         VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {5, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {6, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {7, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {8, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {9, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {10, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {11, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {12, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {13, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
    }};
    for (uint32_t i = advancedTextureBase; i < bindings.size(); ++i)
        bindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                       VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    layout.bindingCount = static_cast<uint32_t>(bindings.size());
    layout.pBindings = bindings.data();
    checkVk(vkCreateDescriptorSetLayout(context_.device, &layout, nullptr,
                                        &pipelines_.descriptorLayout),
            "Create descriptor layout");
    if (context_.bindless)
    {
        const VkDescriptorSetLayoutBinding table[] = {
            {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
            {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, textureTableSize,
             VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
        VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        info.bindingCount = 2;
        info.pBindings = table;
        checkVk(vkCreateDescriptorSetLayout(context_.device, &info, nullptr,
                                            &pipelines_.materialTableLayout),
                "Create material table layout");
    }
    // SSR reads depth, scene uniforms, normal/roughness, Hi-Z and previous HDR.
    layout.bindingCount = 5;
    checkVk(vkCreateDescriptorSetLayout(context_.device, &layout, nullptr,
                                        &pipelines_.ssrDescriptorLayout),
            "Create SSR descriptor layout");
    // Metering shares the HDR input with postprocessing and writes one sum per workgroup.
    const VkDescriptorSetLayoutBinding meterOutput{5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                                                   VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    std::array postprocessBindings{bindings[0], bindings[1], bindings[2],
                                   bindings[3], bindings[4], meterOutput};
    postprocessBindings[3].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    postprocessBindings[0].stageFlags |= VK_SHADER_STAGE_COMPUTE_BIT;
    layout.bindingCount = static_cast<uint32_t>(postprocessBindings.size());
    layout.pBindings = postprocessBindings.data();
    checkVk(vkCreateDescriptorSetLayout(context_.device, &layout, nullptr,
                                        &pipelines_.postprocessDescriptorLayout),
            "Create postprocess descriptor layout");
    layout.bindingCount = 1;
    layout.pBindings = bindings.data();
    checkVk(vkCreateDescriptorSetLayout(context_.device, &layout, nullptr,
                                        &pipelines_.filterDescriptorLayout),
            "Create filter descriptor layout");
    // Forward reads AO, camera depth, normal/roughness and resolved reflections.
    std::array<VkDescriptorSetLayoutBinding, screenSamplerCount> screenBindings{};
    for (uint32_t i = 0; i < screenBindings.size(); ++i)
        screenBindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                             VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    layout.bindingCount = static_cast<uint32_t>(screenBindings.size());
    layout.pBindings = screenBindings.data();
    checkVk(
        vkCreateDescriptorSetLayout(context_.device, &layout, nullptr, &pipelines_.screenLayout),
        "Create screen descriptor layout");
    const std::array<VkDescriptorSetLayoutBinding, 9> frameBindings{{
        {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
         VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
         VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {6, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {7, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {8, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
    }};
    layout.bindingCount = supportsGpuDriven() ? 8u + (context_.maxCompactBatches != 0) : 5u;
    layout.pBindings = frameBindings.data();
    checkVk(vkCreateDescriptorSetLayout(context_.device, &layout, nullptr, &pipelines_.frameLayout),
            "Create frame layout");
    const std::array<VkDescriptorPoolSize, 4> sizes{{
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 16 + screenSamplerCount},
        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 10},
    }};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = 13; // Frame, postprocess, SSR, seven filters, screen and two transmission sets.
    pool.poolSizeCount = static_cast<uint32_t>(sizes.size());
    pool.pPoolSizes = sizes.data();
    checkVk(vkCreateDescriptorPool(context_.device, &pool, nullptr, &descriptorPool_),
            "Create descriptor pool");
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = descriptorPool_;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &pipelines_.frameLayout;
    checkVk(vkAllocateDescriptorSets(context_.device, &allocate, &frameSet_), "Allocate frame set");
    allocate.pSetLayouts = &pipelines_.postprocessDescriptorLayout;
    checkVk(vkAllocateDescriptorSets(context_.device, &allocate, &postprocessSet_),
            "Allocate postprocess set");
    allocate.pSetLayouts = &pipelines_.ssrDescriptorLayout;
    checkVk(vkAllocateDescriptorSets(context_.device, &allocate, &ssrSet_), "Allocate SSR set");
    const VkDescriptorBufferInfo buffer{sceneBuffer_.handle, 0, sizeof(GpuScene)};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstBinding = 1;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    write.pBufferInfo = &buffer;
    for (auto set : {postprocessSet_, ssrSet_})
    {
        write.dstSet = set;
        vkUpdateDescriptorSets(context_.device, 1, &write, 0, nullptr);
    }
    const std::array imageLayouts{pipelines_.filterDescriptorLayout,
                                  pipelines_.filterDescriptorLayout,
                                  pipelines_.filterDescriptorLayout};
    allocate.descriptorSetCount = static_cast<uint32_t>(imageLayouts.size());
    allocate.pSetLayouts = imageLayouts.data();
    checkVk(
        vkAllocateDescriptorSets(context_.device, &allocate, pipelines_.bloomFilter.sets.data()),
        "Allocate Bloom sets");
    checkVk(vkAllocateDescriptorSets(context_.device, &allocate, pipelines_.ssaoFilter.sets.data()),
            "Allocate SSAO sets");
    allocate.descriptorSetCount = static_cast<uint32_t>(transmissionSets_.size());
    checkVk(vkAllocateDescriptorSets(context_.device, &allocate, transmissionSets_.data()),
            "Allocate transmission sets");
    allocate.descriptorSetCount = 1;
    checkVk(vkAllocateDescriptorSets(context_.device, &allocate, &hiZSet_), "Allocate Hi-Z set");
    allocate.pSetLayouts = &pipelines_.screenLayout;
    checkVk(vkAllocateDescriptorSets(context_.device, &allocate, &screenSet_),
            "Allocate screen set");
    // Opaque draws share the transmission shader and need a valid fallback descriptor.
    writeSampledImage(transmissionSets_[0], 0, prefilteredEnvironment_.view, linearMipSampler_);
}

void Renderer::writeSampledImage(VkDescriptorSet set, uint32_t binding, VkImageView view,
                                 VkSampler sampler)
{
    const VkDescriptorImageInfo image{sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set;
    write.dstBinding = binding;
    write.descriptorCount = 1;
    write.descriptorType =
        sampler ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    write.pImageInfo = &image;
    vkUpdateDescriptorSets(context_.device, 1, &write, 0, nullptr);
}

VkSampler Renderer::materialSampler(GpuModel& model, const TextureSampler& state)
{
    if (state == TextureSampler{})
        return sampler_;
    const auto found = std::ranges::find_if(model.samplers,
                                            [&](const auto& entry)
                                            {
                                                return entry.first == state;
                                            });
    if (found != model.samplers.end())
        return found->second;

    const auto addressMode = [](TextureWrap wrap)
    {
        switch (wrap)
        {
        case TextureWrap::MirroredRepeat:
            return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
        case TextureWrap::ClampToEdge:
            return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        default:
            return VK_SAMPLER_ADDRESS_MODE_REPEAT;
        }
    };
    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.magFilter = state.nearestMag ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
    info.minFilter = state.nearestMin ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
    info.mipmapMode = state.mip == MipFilter::Linear ? VK_SAMPLER_MIPMAP_MODE_LINEAR
                                                     : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    info.addressModeU = addressMode(state.wrapU);
    info.addressModeV = addressMode(state.wrapV);
    info.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    // A positive clamp keeps minification active while choosing mip level zero.
    info.maxLod = state.mip == MipFilter::None ? 0.25f : VK_LOD_CLAMP_NONE;
    auto& handle = model.samplers.emplace_back(state, VK_NULL_HANDLE).second;
    checkVk(vkCreateSampler(context_.device, &info, nullptr, &handle), "Create material sampler");
    return handle;
}

void Renderer::createMaterialTable(GpuModel& model, const ModelScene& scene,
                                   const UploadCommands& upload)
{
    // Keep the original material index so the same MeshPrimitive works with either binding path.
    const auto bytes = model.materials.size() * sizeof(GpuStandardMaterial);
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(context_.physicalDevice, &properties);
    if (bytes > properties.limits.maxStorageBufferRange)
        return;

    std::vector<uint8_t> indexed(model.materials.size());
    for (size_t i = 0; i < indexed.size(); ++i)
    {
        const auto& m = model.materials[i];
        indexed[i] = m.alphaMode == AlphaMode::Opaque && !m.gpuIndex && !m.animatedUv;
    }
    // A base color track can animate a standard material without an extension buffer.
    for (const auto& clip : scene.clips)
        for (const auto& track : clip.tracks)
            if (track.binding.target == AnimationTarget::BaseColor)
                indexed[track.binding.index] = false;

    std::vector<GpuStandardMaterial> materials(indexed.size());
    std::vector<VkDescriptorImageInfo> images;
    for (size_t i = 0; i < indexed.size(); ++i)
    {
        if (!indexed[i])
            continue;
        const auto& m = model.materials[i];
        auto& gpu = materials[i];
        gpu.baseColorFactor = m.baseColorFactor;
        gpu.materialParams = {m.normalScale, m.metallicFactor, m.roughnessFactor,
                              m.occlusionStrength};
        gpu.emissiveFactor = glm::vec4(m.emissiveFactor * m.emissiveStrength, 0.0f);
        const bool bc5 =
            model.textures[m.textures[NormalSlot].image]->format == VK_FORMAT_BC5_UNORM_BLOCK;
        gpu.flags = (m.unlit ? unlitFlag : 0) | (bc5 ? bc5NormalFlag : 0);
        for (size_t slot = 0; slot < BaseTextureCount; ++slot)
        {
            const auto& texture = m.textures[slot];
            const auto view = model.textures[texture.image]->view;
            const auto sampler = materialSampler(model, texture.sampler);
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
    model.standardMaterials =
        context_.uploadBuffer(materials.data(), bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, upload);
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = model.pool;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &pipelines_.materialTableLayout;
    checkVk(vkAllocateDescriptorSets(context_.device, &allocate, &model.materialTable),
            "Allocate material table");
    const VkDescriptorBufferInfo buffer{model.standardMaterials.handle, 0, bytes};
    const VkWriteDescriptorSet writes[] = {
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, model.materialTable, 0, 0, 1,
         VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &buffer, nullptr},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, model.materialTable, 1, 0,
         textureTableSize, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, images.data(), nullptr,
         nullptr}};
    vkUpdateDescriptorSets(context_.device, 2, writes, 0, nullptr);
    model.indexedMaterials = std::move(indexed);
}

void Renderer::createModelDescriptors(GpuModel& model, const ModelScene& scene,
                                      const UploadCommands& upload)
{
    const auto count = static_cast<uint32_t>(model.materials.size());
    const std::array<VkDescriptorPoolSize, 3> sizes{{
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
         count * materialSamplerCount + (context_.bindless ? textureTableSize : 0)},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, count * 2},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, count + context_.bindless},
    }};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = count + context_.bindless;
    pool.poolSizeCount = static_cast<uint32_t>(sizes.size());
    pool.pPoolSizes = sizes.data();
    checkVk(vkCreateDescriptorPool(context_.device, &pool, nullptr, &model.pool),
            "Create material pool");
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = model.pool;
    allocate.descriptorSetCount = count;
    const std::vector<VkDescriptorSetLayout> layouts(count, pipelines_.descriptorLayout);
    allocate.pSetLayouts = layouts.data();
    model.sets.resize(count);
    checkVk(vkAllocateDescriptorSets(context_.device, &allocate, model.sets.data()),
            "Allocate material descriptor sets");
    const VkDescriptorBufferInfo buffer{sceneBuffer_.handle, 0, sizeof(GpuScene)};
    const VkDescriptorBufferInfo geometry{model.geometryData.handle ? model.geometryData.handle
                                                                    : emptyGeometryBuffer_.handle,
                                          0, VK_WHOLE_SIZE};
    const auto lightingView = model.environment.view;
    const VkDescriptorBufferInfo irradiance{
        lightingView ? model.irradiance.handle : irradiance_.handle, 0, sizeof(IrradianceSH)};
    const VkDescriptorImageInfo prefiltered{
        environmentSampler_, lightingView ? lightingView : prefilteredEnvironment_.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo sheenEnvironment{
        environmentSampler_, lightingView ? lightingView : prefilteredSheen_.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo brdf{clampSampler_, brdfLut_.view,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo shadow{shadowSampler_, shadowMap_.view,
                                       VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo pointShadow{shadowSampler_, pointShadowMap_.view,
                                            VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo spotShadow{shadowSampler_, spotShadowMap_.view,
                                           VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    for (size_t i = 0; i < model.materials.size(); ++i)
    {
        const auto& material = model.materials[i];
        std::array<VkDescriptorImageInfo, MaterialTextureCount> materialImages;
        for (size_t slot = 0; slot < materialImages.size(); ++slot)
        {
            const auto& texture = material.textures[slot];
            materialImages[slot] = {materialSampler(model, texture.sampler),
                                    model.textures[texture.image]->view,
                                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        }
        std::array<const VkDescriptorImageInfo*, materialBindingCount> images{
            &materialImages[BaseColorSlot],
            nullptr,
            &materialImages[NormalSlot],
            &materialImages[MetallicRoughnessSlot],
            &sheenEnvironment,
            nullptr,
            &prefiltered,
            &brdf,
            &materialImages[OcclusionSlot],
            &shadow,
            &materialImages[EmissiveSlot],
            &pointShadow,
            &spotShadow};
        for (uint32_t binding = advancedTextureBase; binding < materialBindingCount; ++binding)
            images[binding] = &materialImages[BaseTextureCount + binding - advancedTextureBase];
        std::array<VkWriteDescriptorSet, materialBindingCount> writes{};
        for (uint32_t binding = 0; binding < images.size(); ++binding)
        {
            auto& write = writes[binding];
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = model.sets[i];
            write.dstBinding = binding;
            write.descriptorCount = 1;
            write.pImageInfo = images[binding];
            write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            if (binding == 1 || binding == 5)
            {
                write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
                write.pBufferInfo = binding == 1 ? &buffer : &irradiance;
            }
            else if (binding == 13)
            {
                write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                write.pBufferInfo = &geometry;
            }
        }
        vkUpdateDescriptorSets(context_.device, static_cast<uint32_t>(writes.size()), writes.data(),
                               0, nullptr);
    }
    if (context_.bindless)
        createMaterialTable(model, scene, upload);
}
