#include "Renderer.h"
#include "ShaderTypes.h"
#include "SphericalHarmonics.h"
#include <algorithm>
#include <cfloat>
#include <filesystem>
#include <fstream>

static VkShaderModule loadShader(VkDevice device, const char* filename)
{
    const auto path = std::filesystem::path(KOSMOS_SHADER_DIR) / filename;
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file)
        throw std::runtime_error("Cannot open shader: " + path.string());
    const auto size = file.tellg();
    if (size <= 0 || size % sizeof(uint32_t) != 0)
        throw std::runtime_error("Invalid SPIR-V size: " + path.string());
    std::vector<uint32_t> code(static_cast<size_t>(size) / sizeof(uint32_t));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(code.data()), static_cast<std::streamsize>(size)))
        throw std::runtime_error("Cannot read shader: " + path.string());
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = static_cast<size_t>(size);
    info.pCode = code.data();
    VkShaderModule shader{};
    checkVk(vkCreateShaderModule(device, &info, nullptr, &shader), "Create shader module");
    return shader;
}

VkPipeline VulkanContext::createComputePipeline(VkPipelineLayout layout, const char* filename)
{
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.module = loadShader(device, filename);
    info.stage.pName = "computeMain";
    info.layout = layout;
    VkPipeline pipeline{};
    const auto result =
        vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
    vkDestroyShaderModule(device, info.stage.module, nullptr);
    checkVk(result, "Create compute pipeline");
    return pipeline;
}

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
    checkVk(vkCreateDescriptorSetLayout(context_.device, &layout, nullptr, &descriptorLayout_),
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
        checkVk(vkCreateDescriptorSetLayout(context_.device, &info, nullptr, &materialTableLayout_),
                "Create material table layout");
    }
    // SSR reads depth, scene uniforms, normal/roughness, Hi-Z and previous HDR.
    layout.bindingCount = 5;
    checkVk(vkCreateDescriptorSetLayout(context_.device, &layout, nullptr, &ssrDescriptorLayout_),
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
                                        &postprocessDescriptorLayout_),
            "Create postprocess descriptor layout");
    layout.bindingCount = 1;
    layout.pBindings = bindings.data();
    checkVk(
        vkCreateDescriptorSetLayout(context_.device, &layout, nullptr, &filterDescriptorLayout_),
        "Create filter descriptor layout");
    // Forward reads AO, camera depth, normal/roughness and resolved reflections.
    std::array<VkDescriptorSetLayoutBinding, screenSamplerCount> screenBindings{};
    for (uint32_t i = 0; i < screenBindings.size(); ++i)
        screenBindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                             VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    layout.bindingCount = static_cast<uint32_t>(screenBindings.size());
    layout.pBindings = screenBindings.data();
    checkVk(vkCreateDescriptorSetLayout(context_.device, &layout, nullptr, &screenLayout_),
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
    checkVk(vkCreateDescriptorSetLayout(context_.device, &layout, nullptr, &frameLayout_),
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
    allocate.pSetLayouts = &frameLayout_;
    checkVk(vkAllocateDescriptorSets(context_.device, &allocate, &frameSet_), "Allocate frame set");
    allocate.pSetLayouts = &postprocessDescriptorLayout_;
    checkVk(vkAllocateDescriptorSets(context_.device, &allocate, &postprocessSet_),
            "Allocate postprocess set");
    allocate.pSetLayouts = &ssrDescriptorLayout_;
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
    const std::array imageLayouts{filterDescriptorLayout_, filterDescriptorLayout_,
                                  filterDescriptorLayout_};
    allocate.descriptorSetCount = static_cast<uint32_t>(imageLayouts.size());
    allocate.pSetLayouts = imageLayouts.data();
    checkVk(vkAllocateDescriptorSets(context_.device, &allocate, bloom_.sets.data()),
            "Allocate Bloom sets");
    checkVk(vkAllocateDescriptorSets(context_.device, &allocate, ssao_.sets.data()),
            "Allocate SSAO sets");
    allocate.descriptorSetCount = static_cast<uint32_t>(transmissionSets_.size());
    checkVk(vkAllocateDescriptorSets(context_.device, &allocate, transmissionSets_.data()),
            "Allocate transmission sets");
    allocate.descriptorSetCount = 1;
    checkVk(vkAllocateDescriptorSets(context_.device, &allocate, &hiZSet_), "Allocate Hi-Z set");
    allocate.pSetLayouts = &screenLayout_;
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

VkSampler Renderer::materialSampler(ModelResources& model, const TextureSampler& state)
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

void Renderer::createMaterialTable(ModelResources& model, const ModelScene& scene,
                                   const UploadCommands& upload)
{
    // Keep the original material index so the same Draw works with either binding path.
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
            model.textures[m.textures[NormalSlot].image].format == VK_FORMAT_BC5_UNORM_BLOCK;
        gpu.flags = (m.unlit ? unlitFlag : 0) | (bc5 ? bc5NormalFlag : 0);
        for (size_t slot = 0; slot < BaseTextureCount; ++slot)
        {
            const auto& texture = m.textures[slot];
            const auto view = model.textures[texture.image].view;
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
    allocate.pSetLayouts = &materialTableLayout_;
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

void Renderer::createModelDescriptors(ModelResources& model, const ModelScene& scene,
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
    const std::vector<VkDescriptorSetLayout> layouts(count, descriptorLayout_);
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
                                    model.textures[texture.image].view,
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

Renderer::TopologyPipelines& Renderer::geometryPipelines(PipelineType type)
{
    switch (type)
    {
    case PipelineType::Mesh:
        return meshPipelines_;
    case PipelineType::Standard:
        return standardPipelines_;
    case PipelineType::Bindless:
        return bindlessPipelines_;
    case PipelineType::StandardMasked:
        return maskedPipelines_;
    case PipelineType::Transparent:
        return transparentPipelines_;
    case PipelineType::Picking:
        return pickingPipelines_;
    case PipelineType::Depth:
        return depthPipelines_;
    case PipelineType::Surface:
        return surfacePipelines_;
    case PipelineType::BindlessSurface:
        return bindlessSurfacePipelines_;
    default:
        throw std::logic_error("Expected a geometry pipeline");
    }
}

void Renderer::createPipeline(PipelineType type)
{
    const bool surface = type == PipelineType::Surface || type == PipelineType::BindlessSurface;
    const bool bindless = type == PipelineType::Bindless || type == PipelineType::BindlessSurface;
    const bool standard =
        bindless || type == PipelineType::Standard || type == PipelineType::StandardMasked;
    const bool transparent = type == PipelineType::Transparent;
    const bool mesh = !surface && (type == PipelineType::Mesh || standard || transparent);
    const bool picking = type == PipelineType::Picking;
    const bool depthOnly = type == PipelineType::Depth;
    const bool geometry = mesh || picking || depthOnly || surface;
    const bool ssao = type == PipelineType::Ssao;
    const bool bloom = type == PipelineType::Bloom;
    const bool hiZ = type == PipelineType::HiZ;
    const bool ssr = type == PipelineType::Ssr;
    const bool filter = bloom || ssao || hiZ;
    const bool postprocess = type == PipelineType::Postprocess;
    auto& pipelineLayout = filter        ? filterPipelineLayout_
                           : ssr         ? ssrPipelineLayout_
                           : postprocess ? postprocessPipelineLayout_
                                         : pipelineLayout_;
    if (!pipelineLayout)
    {
        const VkPushConstantRange push{
            VkShaderStageFlags(filter ? VK_SHADER_STAGE_FRAGMENT_BIT
                                      : VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT),
            0, filter ? uint32_t(sizeof(glm::vec4)) : uint32_t(sizeof(DrawConstants))};
        VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        const std::array sceneLayouts{descriptorLayout_, frameLayout_, filterDescriptorLayout_,
                                      screenLayout_, materialTableLayout_};
        layout.setLayoutCount = geometry ? (context_.bindless ? 5u : 4u) : 1u;
        layout.pSetLayouts = filter        ? &filterDescriptorLayout_
                             : ssr         ? &ssrDescriptorLayout_
                             : postprocess ? &postprocessDescriptorLayout_
                                           : sceneLayouts.data();
        layout.pushConstantRangeCount = geometry || filter ? 1 : 0;
        layout.pPushConstantRanges = &push;
        checkVk(vkCreatePipelineLayout(context_.device, &layout, nullptr, &pipelineLayout),
                "Create pipeline layout");
    }

    std::array<VkShaderModule, 2> modules{};
    try
    {
        const std::string shader = bindless          ? "bindless"
                                   : standard        ? "standard"
                                   : depthOnly       ? "depth"
                                   : picking         ? "picking"
                                   : mesh || surface ? "forward"
                                   : ssao            ? "ssao"
                                   : hiZ             ? "hiz"
                                   : ssr             ? "ssr"
                                   : bloom           ? "bloom"
                                                     : "postprocess";
        const bool directOnly = geometry && !supportsGpuDriven();
        const auto vertexShader = directOnly ? "direct_" + shader : shader;
        modules[0] = loadShader(context_.device, (vertexShader + ".vertex.spv").c_str());
        const std::string fragment = type == PipelineType::StandardMasked ? "standard_masked"
                                     : surface && bindless                ? "bindless_surface"
                                     : surface                            ? "surface"
                                                                          : shader;
        modules[1] = loadShader(context_.device, (fragment + ".fragment.spv").c_str());
        std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
        for (auto& stage : stages)
            stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = modules[0];
        stages[0].pName = "vertexMain";
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = modules[1];
        stages[1].pName = "fragmentMain";

        const VkVertexInputBindingDescription binding{0, sizeof(Vertex),
                                                      VK_VERTEX_INPUT_RATE_VERTEX};
        static_assert(sizeof(glm::vec2) == 2 * sizeof(float));
        const std::array<VkVertexInputAttributeDescription, 11> attributes{{
            {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, position)},
            {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, uv)},
            {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, color)},
            {3, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, normal)},
            {4, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, tangent)},
            {5, 0, VK_FORMAT_R32G32B32A32_SFLOAT,
             offsetof(Vertex, uv) + NormalSlot * sizeof(glm::vec2)},
            {6, 0, VK_FORMAT_R32G32B32A32_SFLOAT,
             offsetof(Vertex, uv) + OcclusionSlot * sizeof(glm::vec2)},
            {7, 0, VK_FORMAT_R16G16B16A16_UINT, offsetof(Vertex, joints)},
            {8, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, weights)},
            {9, 0, VK_FORMAT_R32G32_UINT, offsetof(Vertex, morph)},
            {10, 0, VK_FORMAT_R32_UINT, offsetof(Vertex, advancedUv)},
        }};
        const std::array shadowAttributes{attributes[0], attributes[1], attributes[2],
                                          attributes[7], attributes[8], attributes[9]};
        VkPipelineVertexInputStateCreateInfo vertex{
            VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vertex.vertexBindingDescriptionCount = geometry ? 1 : 0;
        vertex.pVertexBindingDescriptions = &binding;
        // Only the extended vertex shader consumes the final advanced UV attribute.
        vertex.vertexAttributeDescriptionCount =
            depthOnly || picking ? static_cast<uint32_t>(shadowAttributes.size())
            : standard           ? static_cast<uint32_t>(attributes.size() - 1)
            : geometry           ? static_cast<uint32_t>(attributes.size())
                                 : 0;
        vertex.pVertexAttributeDescriptions =
            depthOnly || picking ? shadowAttributes.data() : attributes.data();
        VkPipelineInputAssemblyStateCreateInfo assembly{
            VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewport{
            VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport.viewportCount = viewport.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo raster{
            VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        raster.polygonMode = VK_POLYGON_MODE_FILL;
        raster.cullMode = VK_CULL_MODE_NONE;
        raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        raster.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo samples{
            VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        samples.rasterizationSamples = mesh ? sceneSamples_ : VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo depth{
            VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        depth.depthTestEnable = geometry;
        depth.depthWriteEnable = geometry && !transparent;
        // Camera passes use reversed Z. The shared depth pipeline also renders forward-Z shadows.
        depth.depthCompareOp = VK_COMPARE_OP_GREATER;
        VkPipelineColorBlendAttachmentState attachment{};
        attachment.blendEnable = transparent;
        attachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        attachment.colorBlendOp = VK_BLEND_OP_ADD;
        attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        attachment.alphaBlendOp = VK_BLEND_OP_ADD;
        attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                    VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        if (picking)
            attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT;
        VkPipelineColorBlendStateCreateInfo blend{
            VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        blend.attachmentCount = depthOnly ? 0 : 1;
        blend.pAttachments = &attachment;
        const std::array states{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
                                VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_FRONT_FACE,
                                VK_DYNAMIC_STATE_DEPTH_COMPARE_OP};
        VkPipelineDynamicStateCreateInfo dynamic{
            VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamic.dynamicStateCount = depthOnly ? 5 : geometry ? 4 : 2;
        dynamic.pDynamicStates = states.data();
        VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
        rendering.colorAttachmentCount = depthOnly ? 0 : 1;
        rendering.pColorAttachmentFormats = postprocess ? &format_
                                            : picking   ? &objectIdFormat
                                            : ssao      ? &aoFormat
                                            : hiZ       ? &hiZFormat
                                                        : &hdrFormat;
        rendering.depthAttachmentFormat = geometry ? depthFormat_ : VK_FORMAT_UNDEFINED;
        VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        info.pNext = &rendering;
        info.stageCount = static_cast<uint32_t>(stages.size());
        info.pStages = stages.data();
        info.pVertexInputState = &vertex;
        info.pInputAssemblyState = &assembly;
        info.pViewportState = &viewport;
        info.pRasterizationState = &raster;
        info.pMultisampleState = &samples;
        info.pDepthStencilState = &depth;
        info.pColorBlendState = &blend;
        info.pDynamicState = &dynamic;
        info.layout = pipelineLayout;
        if (geometry)
        {
            auto& pipelines = geometryPipelines(type);
            constexpr std::array topologies{VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
                                            VK_PRIMITIVE_TOPOLOGY_LINE_LIST,
                                            VK_PRIMITIVE_TOPOLOGY_POINT_LIST};
            static_assert(topologies.size() == TopologyPipelines{}.size());
            for (size_t i = 0; i < (bindless ? 1u : pipelines.size()); ++i)
            {
                assembly.topology = topologies[i];
                checkVk(vkCreateGraphicsPipelines(context_.device, VK_NULL_HANDLE, 1, &info,
                                                  nullptr, &pipelines[i]),
                        "Create geometry pipeline");
            }
            if (depthOnly)
            {
                // Opaque sun casters only need rasterized depth. Masks still need alpha testing,
                // and local lights write radial depth in the fragment shader.
                assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
                info.stageCount = 1;
                checkVk(vkCreateGraphicsPipelines(context_.device, VK_NULL_HANDLE, 1, &info,
                                                  nullptr, &opaqueSunDepth_),
                        "Create opaque sun depth pipeline");
            }
        }
        else
        {
            auto& pipeline = ssao    ? ssao_.pipeline
                             : hiZ   ? hiZPipeline_
                             : ssr   ? ssrPipeline_
                             : bloom ? bloom_.pipeline
                                     : postprocessPipeline_;
            checkVk(vkCreateGraphicsPipelines(context_.device, VK_NULL_HANDLE, 1, &info, nullptr,
                                              &pipeline),
                    "Create graphics pipeline");
        }
    }
    catch (...)
    {
        for (auto module : modules)
            vkDestroyShaderModule(context_.device, module, nullptr);
        throw;
    }
    // Pipeline creation consumes the shader code; modules need not stay alive.
    for (auto module : modules)
        vkDestroyShaderModule(context_.device, module, nullptr);
}

void Renderer::destroyPipelines(TopologyPipelines& pipelines)
{
    for (auto& pipeline : pipelines)
    {
        vkDestroyPipeline(context_.device, pipeline, nullptr);
        pipeline = VK_NULL_HANDLE;
    }
}
