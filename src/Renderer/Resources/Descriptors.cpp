#include "Renderer/Lighting/SphericalHarmonics.h"
#include "Renderer/RenderPipeline.h"
#include "Renderer/ShaderTypes.h"
#include <algorithm>

void RenderPipeline::createDescriptors()
{
    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
    sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    samplers_.initialize();
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW =
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.maxLod = 0.0f;
    checkVk(vkCreateSampler(context_.device, &sampler, nullptr, &clampSampler_),
            "Create clamp sampler");
    sampler.maxLod = VK_LOD_CLAMP_NONE;
    checkVk(vkCreateSampler(context_.device, &sampler, nullptr, &linearMipSampler_),
            "Create linear mip sampler");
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
    // Keep the shader's material binding numbers stable. Binding 1 is reserved.
    bindings[1].descriptorCount = 0;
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
    // SSR and TAA share depth, scene uniforms, pass inputs and a history sampler.
    bindings[1].descriptorCount = 1;
    layout.bindingCount = 5;
    checkVk(vkCreateDescriptorSetLayout(context_.device, &layout, nullptr,
                                        &pipelines_.temporalDescriptorLayout),
            "Create temporal descriptor layout");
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
    const std::array<VkDescriptorSetLayoutBinding, 10> frameBindings{{
        {9, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
         VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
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
    layout.bindingCount =
        context_.supportsGpuDriven() ? 9u + (context_.maxCompactBatches != 0) : 6u;
    layout.pBindings = frameBindings.data();
    checkVk(vkCreateDescriptorSetLayout(context_.device, &layout, nullptr, &pipelines_.frameLayout),
            "Create frame layout");
    for (auto& slot : frames_.slots())
        createFrameDescriptors(slot.resources);
}

void RenderPipeline::createFrameDescriptors(FrameResources& resources)
{
    auto& sets = resources.descriptors;
    const std::array<VkDescriptorPoolSize, 4> sizes{{
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 20 + screenSamplerCount},
        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 10},
    }};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets =
        14; // Frame, postprocess, SSR, TAA, seven filters, screen and two transmission sets.
    pool.poolSizeCount = static_cast<uint32_t>(sizes.size());
    pool.pPoolSizes = sizes.data();
    checkVk(vkCreateDescriptorPool(context_.device, &pool, nullptr, &sets.pool),
            "Create descriptor pool");
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = sets.pool;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &pipelines_.frameLayout;
    checkVk(vkAllocateDescriptorSets(context_.device, &allocate, &resources.set),
            "Allocate frame set");
    allocate.pSetLayouts = &pipelines_.postprocessDescriptorLayout;
    checkVk(vkAllocateDescriptorSets(context_.device, &allocate, &sets.postprocess),
            "Allocate postprocess set");
    allocate.pSetLayouts = &pipelines_.temporalDescriptorLayout;
    checkVk(vkAllocateDescriptorSets(context_.device, &allocate, &sets.ssr), "Allocate SSR set");
    checkVk(vkAllocateDescriptorSets(context_.device, &allocate, &sets.taa), "Allocate TAA set");
    const VkDescriptorBufferInfo buffer{resources.scene.handle, 0, sizeof(GpuScene)};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstBinding = 1;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    write.pBufferInfo = &buffer;
    for (auto set : {sets.postprocess, sets.ssr, sets.taa})
    {
        write.dstSet = set;
        vkUpdateDescriptorSets(context_.device, 1, &write, 0, nullptr);
    }
    write.dstSet = resources.set;
    write.dstBinding = 9;
    vkUpdateDescriptorSets(context_.device, 1, &write, 0, nullptr);
    const std::array imageLayouts{pipelines_.filterDescriptorLayout,
                                  pipelines_.filterDescriptorLayout,
                                  pipelines_.filterDescriptorLayout};
    allocate.descriptorSetCount = static_cast<uint32_t>(imageLayouts.size());
    allocate.pSetLayouts = imageLayouts.data();
    checkVk(vkAllocateDescriptorSets(context_.device, &allocate, sets.bloom.data()),
            "Allocate Bloom sets");
    checkVk(vkAllocateDescriptorSets(context_.device, &allocate, sets.ssao.data()),
            "Allocate SSAO sets");
    allocate.descriptorSetCount = static_cast<uint32_t>(sets.transmission.size());
    checkVk(vkAllocateDescriptorSets(context_.device, &allocate, sets.transmission.data()),
            "Allocate transmission sets");
    allocate.descriptorSetCount = 1;
    checkVk(vkAllocateDescriptorSets(context_.device, &allocate, &sets.hiZ), "Allocate Hi-Z set");
    allocate.pSetLayouts = &pipelines_.screenLayout;
    checkVk(vkAllocateDescriptorSets(context_.device, &allocate, &sets.screen),
            "Allocate screen set");
    // Opaque draws share the transmission shader and need a valid fallback descriptor.
    writeSampledImage(sets.transmission[0], 0, environment_.prefiltered.view, linearMipSampler_);
}

void RenderPipeline::writeSampledImage(VkDescriptorSet set, uint32_t binding, VkImageView view,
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

void RenderPipeline::createModelDescriptors(GpuModel& model, const ModelScene& scene,
                                            const UploadCommands& upload)
{
    const VkDescriptorBufferInfo geometry{model.geometry->data.handle ? model.geometry->data.handle
                                                                      : emptyGeometry_.handle,
                                          0, VK_WHOLE_SIZE};
    const auto lightingView = model.environment.view;
    const VkDescriptorBufferInfo irradiance{lightingView ? model.irradiance.handle
                                                         : environment_.irradiance.handle,
                                            0, sizeof(IrradianceSH)};
    const VkDescriptorImageInfo prefiltered{
        environment_.sampler, lightingView ? lightingView : environment_.prefiltered.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo sheenEnvironment{
        environment_.sampler, lightingView ? lightingView : environment_.sheen.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo brdf{clampSampler_, environment_.brdfLut.view,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo shadow{shadowSampler_, shadowMap_.view,
                                       VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo pointShadow{shadowSampler_, pointShadowMap_.view,
                                            VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo spotShadow{shadowSampler_, spotShadowMap_.view,
                                           VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    const MaterialResources resources{pipelines_.descriptorLayout,
                                      pipelines_.materialTableLayout,
                                      geometry,
                                      irradiance,
                                      prefiltered,
                                      sheenEnvironment,
                                      brdf,
                                      shadow,
                                      pointShadow,
                                      spotShadow};
    model.materials.createDescriptors(context_, samplers_, resources, scene, upload);
}
