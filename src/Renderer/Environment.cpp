#include "Environment.h"
#include "AssetPath.h"
#include "Renderer.h"
#include "ShaderTypes.h"
#include "SphericalHarmonics.h"
#include "TextureDecoder.h"
#include <bit>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <numbers>

namespace
{
std::vector<float> makeStudioPanorama(VkExtent2D extent)
{
    std::vector<float> pixels;
    pixels.reserve(size_t(extent.width) * extent.height * 4);
    constexpr float tau = 2.0f * std::numbers::pi_v<float>;
    constexpr glm::vec3 ceiling(0.025f, 0.037f, 0.063f);
    constexpr glm::vec3 floor(0.012f, 0.017f, 0.03f);
    constexpr glm::vec3 backdrop(0.105f, 0.135f, 0.19f);
    for (uint32_t y = 0; y < extent.height; ++y)
    {
        const float v = (float(y) + 0.5f) / float(extent.height);
        const float horizon = glm::smoothstep(0.0f, 0.5f, std::min(v, 1.0f - v));
        const auto base = glm::mix(v < 0.5f ? ceiling : floor, backdrop, horizon * horizon);
        const float horizonGlow = std::exp(-340.0f * (v - 0.5f) * (v - 0.5f));
        const float panelHeight = 1.0f - glm::smoothstep(0.085f, 0.105f, std::abs(v - 0.43f));
        const float floorGlow =
            glm::smoothstep(0.50f, 0.63f, v) * (1.0f - glm::smoothstep(0.66f, 0.94f, v));
        for (uint32_t x = 0; x < extent.width; ++x)
        {
            const float u = (float(x) + 0.5f) / float(extent.width);
            const float key = std::cos(tau * (u - 0.08f));
            const float fill = std::cos(tau * (u - 0.30f));
            const float softbox = glm::smoothstep(0.89f, 0.94f, key) * panelHeight;
            const float fillLight = glm::smoothstep(0.67f, 0.94f, fill) * panelHeight;
            const auto spill = glm::mix(glm::vec3(0.05f, 0.11f, 0.21f),
                                        glm::vec3(0.26f, 0.12f, 0.048f), key * 0.5f + 0.5f);
            const auto floorLight =
                glm::smoothstep(0.60f, 1.0f, key) * glm::vec3(0.24f, 0.07f, 0.024f) +
                glm::smoothstep(0.60f, 1.0f, fill) * glm::vec3(0.018f, 0.10f, 0.28f);
            const auto light = base + horizonGlow * spill + floorGlow * floorLight +
                               softbox * glm::vec3(3.0f, 2.35f, 1.68f) +
                               fillLight * glm::vec3(0.54f, 0.80f, 1.28f);
            pixels.insert(pixels.end(), {light.r, light.g, light.b, 1.0f});
        }
    }
    return pixels;
}
} // namespace

RenderSettings environmentDefaults(const IrradianceSH& sh, bool loadedPanorama)
{
    RenderSettings settings;
    // Daylight defaults for the bundled HDR. Keep the procedural studio neutral.
    if (loadedPanorama)
    {
        settings.environmentIntensity = 3750.0f;
        settings.whiteBalance.temperature = -0.7f;
    }

    // Like Filament Viewer, initialize the sun once. The editor can then adjust it independently.
    if (const auto sun = sh.estimateSun())
    {
        settings.sunDirection = sun->direction;
        settings.sunColor = sun->color;
        // Calibrate direct light against the sky for this HDR. The gain only
        // affects the initial sun intensity, never the diffuse or specular IBL.
        const float sunScale = loadedPanorama ? 4.8f : 1.0f;
        settings.sunIntensity = sun->intensity * settings.environmentIntensity * sunScale;

        // Rotate the panorama and sun together. Adjust only the sun's elevation
        // to set the shadow length without tilting the horizon.
        const float horizontal = glm::length(glm::vec2(sun->direction.x, sun->direction.z));
        if (loadedPanorama && horizontal > 1e-5f)
        {
            settings.environmentRotationDegrees = 90.2f;
            constexpr float sunElevationDegrees = 28.5f;
            auto& direction = settings.sunDirection;
            direction.y = -horizontal * std::tan(glm::radians(sunElevationDegrees));
            direction = glm::normalize(direction);
        }
    }
    return settings;
}

SceneLights prepareLights(GpuScene& scene, std::span<const ModelInstance> instances,
                          const RenderSettings& settings, float exposure)
{
    // Rotate the Sun into the world, and rotate lookup directions back into the environment.
    const float yaw = glm::radians(std::remainder(settings.environmentRotationDegrees, 360.0f));
    const auto environmentToWorld = glm::rotate(glm::mat4(1.0f), yaw, glm::vec3(0, 1, 0));
    scene.worldToEnvironment = glm::transpose(environmentToWorld);
    SceneLights lights;
    std::vector<GpuLight> unbounded;
    bool shadowIsBounded = false;
    constexpr float referenceExposure = Exposure::referenceExposure;
    float dominantIntensity = settings.sunIntensity;
    lights.directionalShadow = dominantIntensity > 0.0f;
    if (settings.sunIntensity > 0.0f)
    {
        const auto direction = glm::mat3(environmentToWorld) * settings.sunDirection;
        scene.directional = {glm::vec4(0.0f),
                             glm::vec4(settings.sunColor, dominantIntensity * referenceExposure),
                             glm::vec4(glm::normalize(direction),
                                       static_cast<float>(PunctualLightType::Directional)),
                             glm::vec4(0.0f)};
    }
    for (const auto& instance : instances)
    {
        for (const auto& light : instance.model.scene->lights)
        {
            const bool directional = light.type == PunctualLightType::Directional;
            const float intensity = light.intensity * light.intensityScale;
            if (!std::isfinite(intensity) || intensity <= 0.0f ||
                (directional && intensity <= dominantIntensity) ||
                !instance.nodeVisible(light.node))
                continue;
            const auto world = instance.nodeTransform(light.node);
            glm::vec3 direction(0.0f);
            if (light.type != PunctualLightType::Point)
            {
                direction = glm::vec3(world * glm::vec4(light.localDirection, 0.0f));
                const float length = glm::length(direction);
                if (!std::isfinite(length) || length == 0.0f)
                    continue;
                direction /= length;
            }
            const GpuLight packed{glm::vec4(glm::vec3(world[3]), light.range),
                                  glm::vec4(light.color, intensity * referenceExposure),
                                  glm::vec4(direction, static_cast<float>(light.type)),
                                  glm::vec4(light.coneCosines, light.distanceDecay, 0.0f)};
            if (directional)
            {
                scene.directional = packed;
                dominantIntensity = intensity;
                lights.directionalShadow = light.castsShadows;
                continue;
            }
            auto& list = light.range > 0.0f ? lights.local : unbounded;
            if (light.castsShadows && lights.localShadow < 0)
            {
                lights.localShadow = static_cast<int>(list.size());
                shadowIsBounded = light.range > 0.0f;
            }
            list.push_back(packed);
        }
    }
    // Both lighting paths accumulate in the same order. Preserve the original shadow caster.
    if (shadowIsBounded)
        lights.localShadow += static_cast<int>(unbounded.size());
    scene.clusterGrid.w = static_cast<uint32_t>(unbounded.size());
    if (lights.local.empty())
        lights.local.swap(unbounded);
    else
        lights.local.insert(lights.local.begin(), unbounded.begin(), unbounded.end());
    scene.renderOptions.x = static_cast<uint32_t>(lights.local.size());
    const float environment = settings.environmentIntensity * referenceExposure;
    scene.lighting = {settings.diffuseIbl ? environment * settings.diffuseIblStrength : 0.0f,
                      exposure,
                      settings.specularIbl ? environment * settings.specularIblStrength : 0.0f,
                      settings.bloom && !settings.lightHeatmap ? settings.bloomStrength : 0.0f};
    return lights;
}

VulkanBuffer Renderer::createIrradianceBuffer(const IrradianceSH& sh)
{
    auto buffer = context_.createBuffer(sizeof(sh), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                            VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    void* mapped = nullptr;
    const auto result = vkMapMemory(context_.device, buffer.memory, 0, sizeof(sh), 0, &mapped);
    if (result != VK_SUCCESS)
    {
        context_.destroyBuffer(buffer);
        checkVk(result, "Map irradiance coefficients");
    }
    std::memcpy(mapped, &sh, sizeof(sh));
    vkUnmapMemory(context_.device, buffer.memory);
    return buffer;
}

void Renderer::createEnvironment()
{
    const std::filesystem::path path(u8"" KOSMOS_ENVIRONMENT_PATH);
    const auto load = [&](const float* rgba, VkExtent2D extent)
    {
        constexpr VkFormat format = VK_FORMAT_R32G32B32A32_SFLOAT;
        const VkDeviceSize bytes = VkDeviceSize(extent.width) * extent.height * 4 * sizeof(float);
        const auto sh = IrradianceSH::project(rgba, extent.width, extent.height);
        environment_ = context_.uploadImage(rgba, extent, format, bytes,
                                            std::bit_width(extent.width), commandBuffer_);
        return sh;
    };
    IrradianceSH sh;
    bool loadedPanorama = false;
    try
    {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(context_.physicalDevice, &properties);
        const auto panorama = decodeHdrPanorama(path, properties.limits.maxImageDimension2D);
        sh = load(panorama.pixels.get(), {panorama.width, panorama.height});
        loadedPanorama = true;
        std::clog << "Loaded HDR environment " << pathUtf8(path) << " (" << panorama.width << 'x'
                  << panorama.height << ")\n";
    }
    catch (const std::exception& error)
    {
        std::cerr << "Cannot load " << pathUtf8(path) << " (" << error.what()
                  << "). Using the procedural studio environment.\n";
        constexpr VkExtent2D extent{512, 256};
        const auto pixels = makeStudioPanorama(extent);
        sh = load(pixels.data(), extent);
    }

    irradiance_ = createIrradianceBuffer(sh);
    defaultSettings_ = environmentDefaults(sh, loadedPanorama);
    resetSettings();

    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
    sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sampler.maxLod = VK_LOD_CLAMP_NONE;
    sampler.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    checkVk(vkCreateSampler(context_.device, &sampler, nullptr, &environmentSampler_),
            "Create environment sampler");

    // Stop at 16x8: even rough reflections retain directional lighting.
    prefilteredEnvironment_ = precomputeEnvironment("ibl_prefilter.compute.spv", {256, 128}, 5);
    prefilteredSheen_ = precomputeEnvironment("ibl_prefilter.compute.spv", {128, 64}, 5, true);
    brdfLut_ = precomputeEnvironment("brdf_lut.compute.spv", {256, 256});
    context_.destroyImage(environment_); // Only the filtered lighting maps are needed for drawing.
}

VulkanImage Renderer::precomputeEnvironment(const char* shaderFilename, VkExtent2D extent,
                                            uint32_t mipLevels, bool sheen)
{
    struct Parameters
    {
        float roughness;
        uint32_t sheen;
    };
    constexpr VkFormat format = VK_FORMAT_R32G32B32A32_SFLOAT;
    VkFormatProperties properties;
    vkGetPhysicalDeviceFormatProperties(context_.physicalDevice, format, &properties);
    constexpr VkFormatFeatureFlags required = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT |
                                              VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                              VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    if ((properties.optimalTilingFeatures & required) != required)
        throw std::runtime_error("RGBA32F storage and linear sampling are unsupported");
    constexpr VkImageUsageFlags usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    std::vector<VkImageView> mipViews(mipLevels);
    VulkanImage image =
        context_.createImage(extent, format, usage, VK_IMAGE_ASPECT_COLOR_BIT, mipLevels);

    VkDescriptorSetLayout layout{};
    VkDescriptorPool pool{};
    VkPipelineLayout pipelineLayout{};
    VkPipeline pipeline{};
    const auto release = [&]
    {
        vkDestroyPipeline(context_.device, pipeline, nullptr);
        vkDestroyPipelineLayout(context_.device, pipelineLayout, nullptr);
        vkDestroyDescriptorPool(context_.device, pool, nullptr);
        vkDestroyDescriptorSetLayout(context_.device, layout, nullptr);
        for (auto view : mipViews)
            vkDestroyImageView(context_.device, view, nullptr);
    };
    try
    {
        const std::array<VkDescriptorSetLayoutBinding, 2> bindings{{
            {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        }};
        VkDescriptorSetLayoutCreateInfo layoutInfo{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        layoutInfo.bindingCount = static_cast<uint32_t>(bindings.size());
        layoutInfo.pBindings = bindings.data();
        checkVk(vkCreateDescriptorSetLayout(context_.device, &layoutInfo, nullptr, &layout),
                "Create precompute layout");
        const std::array<VkDescriptorPoolSize, 2> sizes{{
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, mipLevels},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, mipLevels},
        }};
        VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        poolInfo.maxSets = mipLevels;
        poolInfo.poolSizeCount = static_cast<uint32_t>(sizes.size());
        poolInfo.pPoolSizes = sizes.data();
        checkVk(vkCreateDescriptorPool(context_.device, &poolInfo, nullptr, &pool),
                "Create precompute pool");
        VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocate.descriptorPool = pool;
        allocate.descriptorSetCount = mipLevels;
        const std::vector<VkDescriptorSetLayout> layouts(mipLevels, layout);
        allocate.pSetLayouts = layouts.data();
        std::vector<VkDescriptorSet> descriptors(mipLevels);
        checkVk(vkAllocateDescriptorSets(context_.device, &allocate, descriptors.data()),
                "Allocate precompute sets");
        const VkDescriptorImageInfo input{environmentSampler_, environment_.view,
                                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        for (uint32_t level = 0; level < mipLevels; ++level)
        {
            // Storage views expose one mip; each dispatch keeps its own descriptor set.
            VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            view.image = image.handle;
            view.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view.format = format;
            view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, 1, 0, 1};
            checkVk(vkCreateImageView(context_.device, &view, nullptr, &mipViews[level]),
                    "Create precompute mip view");
            const VkDescriptorImageInfo output{VK_NULL_HANDLE, mipViews[level],
                                               VK_IMAGE_LAYOUT_GENERAL};
            std::array<VkWriteDescriptorSet, 2> writes{};
            for (uint32_t i = 0; i < writes.size(); ++i)
            {
                writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                writes[i].dstSet = descriptors[level];
                writes[i].dstBinding = i;
                writes[i].descriptorCount = 1;
            }
            writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[0].pImageInfo = &input;
            writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            writes[1].pImageInfo = &output;
            vkUpdateDescriptorSets(context_.device, static_cast<uint32_t>(writes.size()),
                                   writes.data(), 0, nullptr);
        }
        const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Parameters)};
        VkPipelineLayoutCreateInfo pipelineLayoutInfo{
            VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pipelineLayoutInfo.setLayoutCount = 1;
        pipelineLayoutInfo.pSetLayouts = &layout;
        pipelineLayoutInfo.pushConstantRangeCount = 1;
        pipelineLayoutInfo.pPushConstantRanges = &push;
        checkVk(
            vkCreatePipelineLayout(context_.device, &pipelineLayoutInfo, nullptr, &pipelineLayout),
            "Create precompute pipeline layout");
        pipeline = context_.createComputePipeline(pipelineLayout, shaderFilename);

        context_.beginUpload(commandBuffer_);
        VkImageMemoryBarrier2 source{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        source.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        source.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
        source.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        source.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        source.oldLayout = source.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        source.srcQueueFamilyIndex = source.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        source.image = environment_.handle;
        source.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, 1};
        VkImageMemoryBarrier2 destination = source;
        destination.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
        destination.srcAccessMask = 0;
        destination.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        destination.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        destination.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        destination.image = image.handle;
        destination.subresourceRange.levelCount = mipLevels;
        const std::array barriers{source, destination};
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependency.imageMemoryBarrierCount = static_cast<uint32_t>(barriers.size());
        dependency.pImageMemoryBarriers = barriers.data();
        vkCmdPipelineBarrier2(commandBuffer_, &dependency);
        vkCmdBindPipeline(commandBuffer_, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        for (uint32_t level = 0; level < mipLevels; ++level)
        {
            // Inverse of Filament's normalized LOD = roughness * (2 - roughness).
            const float lod = mipLevels > 1 ? float(level) / float(mipLevels - 1) : 0.0f;
            const Parameters parameters{1.0f - std::sqrt(1.0f - lod), sheen ? 1u : 0u};
            vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout,
                                    0, 1, &descriptors[level], 0, nullptr);
            vkCmdPushConstants(commandBuffer_, pipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0,
                               sizeof(parameters), &parameters);
            vkCmdDispatch(commandBuffer_, (std::max(extent.width >> level, 1u) + 7) / 8,
                          (std::max(extent.height >> level, 1u) + 7) / 8, 1);
        }
        destination.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        destination.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        destination.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        destination.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        destination.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        destination.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        dependency.imageMemoryBarrierCount = 1;
        dependency.pImageMemoryBarriers = &destination;
        vkCmdPipelineBarrier2(commandBuffer_, &dependency);
        context_.endUpload(commandBuffer_);
    }
    catch (...)
    {
        release();
        context_.destroyImage(image);
        throw;
    }
    release();
    std::cout << shaderFilename << ": " << extent.width << 'x' << extent.height << ", " << mipLevels
              << " mip(s)\n";
    return image;
}
