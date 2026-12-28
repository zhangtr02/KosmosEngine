#include "Renderer/RenderPipeline.h"
#include "Renderer/ShaderTypes.h"
#include <algorithm>

void RenderPipeline::createShadowResources()
{
    constexpr VkFormatFeatureFlags required =
        VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    for (auto format : {VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM})
    {
        VkFormatProperties properties;
        vkGetPhysicalDeviceFormatProperties(context_.physicalDevice, format, &properties);
        VkImageFormatProperties cube;
        if ((properties.optimalTilingFeatures & required) == required &&
            vkGetPhysicalDeviceImageFormatProperties(
                context_.physicalDevice, format, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
                VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT, &cube) == VK_SUCCESS)
        {
            depthFormat_ = format;
            break;
        }
    }
    if (!depthFormat_)
        throw std::runtime_error("No supported sampled depth format");
    const auto sampleCounts = [&](VkFormat format, VkImageUsageFlags usage)
    {
        VkImageFormatProperties properties;
        checkVk(vkGetPhysicalDeviceImageFormatProperties(context_.physicalDevice, format,
                                                         VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
                                                         usage, 0, &properties),
                "Query image sample counts");
        return properties.sampleCounts;
    };
    VkPhysicalDeviceProperties deviceProperties;
    vkGetPhysicalDeviceProperties(context_.physicalDevice, &deviceProperties);
    supportedSamples_ = deviceProperties.limits.framebufferColorSampleCounts &
                        deviceProperties.limits.framebufferDepthSampleCounts &
                        sampleCounts(hdrFormat, msaaColorUsage) &
                        sampleCounts(depthFormat_, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
    shadowMap_ = context_.createImage(shadowExtent, depthFormat_,
                                      VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                          VK_IMAGE_USAGE_SAMPLED_BIT,
                                      VK_IMAGE_ASPECT_DEPTH_BIT, 1, VK_SAMPLE_COUNT_1_BIT,
                                      SceneRenderSettings::maxShadowCascades);
    pointShadowMap_ = context_.createImage(
        pointShadowExtent, depthFormat_,
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_IMAGE_ASPECT_DEPTH_BIT, 1, VK_SAMPLE_COUNT_1_BIT, 6, true);
    spotShadowMap_ = context_.createImage(pointShadowExtent, depthFormat_,
                                          VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                              VK_IMAGE_USAGE_SAMPLED_BIT,
                                          VK_IMAGE_ASPECT_DEPTH_BIT);
    const auto createLayerViews = [&](const VulkanImage& image, std::span<VkImageView> layers)
    {
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = image.handle;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = depthFormat_;
        for (uint32_t layer = 0; layer < layers.size(); ++layer)
        {
            view.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, layer, 1};
            checkVk(vkCreateImageView(context_.device, &view, nullptr, &layers[layer]),
                    "Create shadow layer");
        }
    };
    createLayerViews(shadowMap_, shadowLayers_);
    createLayerViews(pointShadowMap_, pointShadowFaces_);
    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.magFilter = sampler.minFilter = VK_FILTER_NEAREST;
    sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW =
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    sampler.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
    checkVk(vkCreateSampler(context_.device, &sampler, nullptr, &shadowSampler_),
            "Create shadow sampler");
    // All descriptors need valid layouts, including the inactive local shadow image.
    context_.beginUpload(frame().command);
    std::array<VkImageMemoryBarrier2, 3> barriers{};
    const std::array images{shadowMap_.handle, pointShadowMap_.handle, spotShadowMap_.handle};
    const std::array layerCounts{uint32_t(shadowLayers_.size()), uint32_t(pointShadowFaces_.size()),
                                 1u};
    for (size_t i = 0; i < barriers.size(); ++i)
    {
        auto& barrier = barriers[i];
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = images[i];
        barrier.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, layerCounts[i]};
    }
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.imageMemoryBarrierCount = static_cast<uint32_t>(barriers.size());
    dependency.pImageMemoryBarriers = barriers.data();
    vkCmdPipelineBarrier2(frame().command, &dependency);
    context_.endUpload(frame().command);
}

void RenderPipeline::configureRenderTargets(VkExtent2D size, VkSampleCountFlagBits samples)
{
    frames_.waitAll();
    destroyRenderTargets();
    sceneExtent_ = size;
    halfExtent_ = {(size.width + 1) / 2, (size.height + 1) / 2};
    if (samples != sceneSamples_)
    {
        pipelines_.reset(pipelines_.meshPipelines);
        pipelines_.reset(pipelines_.standardPipelines);
        pipelines_.reset(pipelines_.bindlessPipelines);
        pipelines_.reset(pipelines_.maskedPipelines);
        pipelines_.reset(pipelines_.transparentPipelines);
        sceneSamples_ = samples;
    }
    VkFormatProperties properties;
    vkGetPhysicalDeviceFormatProperties(context_.physicalDevice, hdrFormat, &properties);
    constexpr VkFormatFeatureFlags required =
        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
        VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT |
        VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
    if ((properties.optimalTilingFeatures & required) != required)
        throw std::runtime_error("RGBA16F color blending, sampling or blitting is unsupported");
    for (auto type : {PipelineType::Mesh, PipelineType::Standard, PipelineType::StandardMasked,
                      PipelineType::Transparent})
        if (!pipelines_.geometry(type).front())
            createPipeline(type);
}

void RenderPipeline::destroyRenderTargets()
{
    resetPicking();
    texturePool_.clear();
    history_.releaseReflections();
    context_.destroyImage(transmissionBackground_);
    sceneExtent_ = {};
}
