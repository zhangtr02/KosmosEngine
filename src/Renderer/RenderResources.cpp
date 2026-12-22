#include "Renderer.h"
#include "ShaderTypes.h"
#include "SphericalHarmonics.h"
#include "TextureDecoder.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>

ModelHandle Renderer::uploadModel(Model&& model, const ImportProgress& progress)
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

    ModelResources replacement;
    replacement.materials = std::move(model.materials);
    replacement.draws = std::move(model.draws);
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
                    for (auto& draw : replacement.draws)
                        if (draw.firstInstance)
                            draw.firstInstance +=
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
        replacement.textures.resize(model.textures.size());
        for (size_t i = 0; i < model.textures.size(); ++i)
        {
            if (progress)
                progress(ImportStage::UploadingTextures);
            replacement.textures[i] = createTexture(model.textures[i], upload);
            replacement.textureBytes += replacement.textures[i].bytes;
        }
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
        auto scene = std::make_shared<ModelScene>(std::move(model.scene));
        std::lock_guard lock(modelsMutex_);
        size_t index = 0;
        while (index < models_.size() && models_[index].resources)
            ++index;
        if (index == models_.size())
            models_.emplace_back();
        auto& slot = models_[index];
        ModelHandle handle{{index, slot.generation}, model.bounds, std::move(scene)};
        slot.resources.emplace(std::move(replacement));
        return handle;
    }
    catch (...)
    {
        destroyModel(replacement);
        throw;
    }
}

bool Renderer::releaseModel(ModelId id)
{
    std::lock_guard lock(modelsMutex_);
    if (id.index >= models_.size() || !models_[id.index].live(id.generation))
        return false;
    models_[id.index].pendingDestroy = true;
    return true;
}

// One frame in flight. Only recycle slots after the previous submission's fence.
void Renderer::collectModels(std::span<const ModelInstance> instances)
{
    std::lock_guard lock(modelsMutex_);
    auto& profile = profiler_.current;
    profile.instances = instances.size();
    for (auto& slot : models_)
    {
        if (!slot.resources)
            continue;
        auto& model = *slot.resources;
        if (slot.pendingDestroy)
        {
            destroyModel(model);
            slot.resources.reset();
            slot.pendingDestroy = false;
            if (++slot.generation == 0)
                ++slot.generation;
            continue;
        }
        ++profile.models;
        profile.modelBufferBytes += model.vertices.bytes + model.indices.bytes +
                                    model.geometryData.bytes + model.standardMaterials.bytes +
                                    model.irradiance.bytes;
        profile.modelTextureBytes += model.textureBytes + model.environment.bytes;
    }

    // Validate once per instance before acquiring a swapchain image or recording any draws.
    for (const auto& instance : instances)
    {
        const auto id = instance.model.id;
        if (id.index >= models_.size() || !models_[id.index].live(id.generation))
            throw std::runtime_error("Scene references an unloaded model");
    }
}

void Renderer::destroyModel(ModelResources& model)
{
    vkDestroyDescriptorPool(context_.device, model.pool, nullptr);
    context_.destroyBuffer(model.standardMaterials);
    context_.destroyImage(model.environment);
    context_.destroyBuffer(model.irradiance);
    for (const auto& entry : model.samplers)
        vkDestroySampler(context_.device, entry.second, nullptr);
    for (auto& texture : model.textures)
        context_.destroyImage(texture);
    context_.destroyBuffer(model.indices);
    context_.destroyBuffer(model.vertices);
    context_.destroyBuffer(model.geometryData);
}

VulkanImage Renderer::createTexture(const TextureSource& source, const UploadCommands& upload)
{
    VkFormat format = source.srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    if (!source.hasImage())
    {
        const auto fallback = source.flatNormal ? std::array<uint8_t, 4>{128, 128, 255, 255}
                                                : std::array<uint8_t, 4>{255, 255, 255, 255};
        return context_.uploadImage(fallback.data(), {1, 1}, format, fallback.size(), 1,
                                    upload.command, upload.fence);
    }
    if (source.encoding == TextureEncoding::Dds && !context_.bcTextures)
        throw std::runtime_error("DDS textures require Vulkan BC texture support");
    VkPhysicalDeviceProperties deviceProperties;
    vkGetPhysicalDeviceProperties(context_.physicalDevice, &deviceProperties);
    const auto texture = decodeTexture(source, deviceProperties.limits.maxImageDimension2D);
    const VkExtent2D extent{texture.width, texture.height};
    switch (texture.format)
    {
    case TextureFormat::Bc1:
        format = source.srgb ? VK_FORMAT_BC1_RGBA_SRGB_BLOCK : VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
        break;
    case TextureFormat::Bc3:
        format = source.srgb ? VK_FORMAT_BC3_SRGB_BLOCK : VK_FORMAT_BC3_UNORM_BLOCK;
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
    auto image = context_.uploadImage(texture.data.get(), extent, format, texture.bytes, mipLevels,
                                      upload.command, upload.fence, texture.mipOffsets);
    std::cout << "Texture: " << extent.width << 'x' << extent.height << ", " << mipLevels
              << " mip levels\n";
    return image;
}

void Renderer::createShadowResources()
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
    settings.msaaSamples = supportsMsaa(4) ? 4 : supportsMsaa(2) ? 2 : 1;
    shadowMap_ = context_.createImage(
        shadowExtent, depthFormat_,
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_IMAGE_ASPECT_DEPTH_BIT, 1, VK_SAMPLE_COUNT_1_BIT, SceneRenderSettings::maxShadowCascades);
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
    context_.beginUpload(commandBuffer_);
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
    vkCmdPipelineBarrier2(commandBuffer_, &dependency);
    context_.endUpload(commandBuffer_);
}

void Renderer::configureRenderTargets(VkExtent2D size, VkSampleCountFlagBits samples)
{
    destroyRenderTargets();
    sceneExtent_ = size;
    halfExtent_ = {(size.width + 1) / 2, (size.height + 1) / 2};
    if (samples != sceneSamples_)
    {
        destroyPipelines(meshPipelines_);
        destroyPipelines(standardPipelines_);
        destroyPipelines(bindlessPipelines_);
        destroyPipelines(maskedPipelines_);
        destroyPipelines(transparentPipelines_);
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
        if (!geometryPipelines(type).front())
            createPipeline(type);
}

void Renderer::ensureStorageBuffer(VulkanBuffer& buffer, VkDeviceSize& capacity, VkDeviceSize bytes,
                                   uint32_t binding, VkMemoryPropertyFlags memory,
                                   VkBufferUsageFlags extraUsage)
{
    if (bytes > capacity)
    {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(context_.physicalDevice, &properties);
        if (bytes > properties.limits.maxStorageBufferRange)
            throw std::runtime_error("Frame data exceeds the device storage buffer limit");
        const auto size = std::min<VkDeviceSize>(std::max(bytes, capacity * 2),
                                                 properties.limits.maxStorageBufferRange);
        auto replacement =
            context_.createBuffer(size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | extraUsage, memory);
        context_.destroyBuffer(buffer);
        buffer = replacement;
        capacity = size;
        const VkDescriptorBufferInfo info{buffer.handle, 0, size};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = frameSet_;
        write.dstBinding = binding;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        write.pBufferInfo = &info;
        vkUpdateDescriptorSets(context_.device, 1, &write, 0, nullptr);
    }
}

void* Renderer::mapStorageBuffer(VulkanBuffer& buffer, VkDeviceSize& capacity, VkDeviceSize bytes,
                                 uint32_t binding, bool hasData)
{
    ensureStorageBuffer(buffer, capacity, bytes, binding,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (!hasData)
        return nullptr;
    void* mapped = nullptr;
    checkVk(vkMapMemory(context_.device, buffer.memory, 0, bytes, 0, &mapped),
            "Map frame storage buffer");
    return mapped;
}

void Renderer::uploadLights(std::span<const GpuLight> lights)
{
    const auto upload = [&]<typename T>(VulkanBuffer& buffer, VkDeviceSize& capacity,
                                        uint32_t binding, std::span<const T> data)
    {
        // Even an empty list needs a valid descriptor for the shared pipeline layout.
        const auto bytes = std::max(sizeof(T), data.size_bytes());
        if (void* mapped = mapStorageBuffer(buffer, capacity, bytes, binding, !data.empty()))
        {
            std::memcpy(mapped, data.data(), data.size_bytes());
            vkUnmapMemory(context_.device, buffer.memory);
        }
    };
    upload(lightBuffer_, lightBufferSize_, 3, lights);
    upload(clusterBuffer_, clusterBufferSize_, 4, clusters_.records());
}

void Renderer::uploadPose(std::span<const RenderInstance> instances, size_t jointCount,
                          size_t morphCount, size_t materialCount)
{
    const auto upload = [&]<typename T>(VulkanBuffer& buffer, VkDeviceSize& capacity, size_t count,
                                        uint32_t binding, uint32_t RenderInstance::* offset,
                                        std::span<const T> RenderInstance::* values)
    {
        auto* mapped = static_cast<std::byte*>(
            mapStorageBuffer(buffer, capacity, count * sizeof(T), binding, count > 1));
        if (!mapped)
            return;
        for (const auto& instance : instances)
            if (const auto first = instance.*offset)
            {
                const auto data = instance.*values;
                std::memcpy(mapped + first * sizeof(T), data.data(), data.size_bytes());
            }
        vkUnmapMemory(context_.device, buffer.memory);
    };
    upload(jointBuffer_, jointBufferSize_, jointCount, 0, &RenderInstance::jointOffset,
           &RenderInstance::joints);
    upload(morphWeightBuffer_, morphWeightBufferSize_, morphCount, 1, &RenderInstance::morphOffset,
           &RenderInstance::weights);
    auto* mapped = static_cast<std::byte*>(mapStorageBuffer(materialBuffer_, materialBufferSize_,
                                                            materialCount * sizeof(GpuMaterial), 2,
                                                            materialCount > 1));
    if (!mapped)
        return;
    for (const auto& instance : instances)
        for (const auto& material : instance.materials)
            if (material.gpuIndex)
            {
                GpuMaterial gpu{};
                gpu.advanced = material.advanced;
                if (material.animatedUv)
                    for (size_t slot = 0; slot < gpu.uv.size(); ++slot)
                    {
                        const auto& uv = material.uv[slot];
                        const float c = std::cos(uv.rotation), s = std::sin(uv.rotation);
                        gpu.uv[slot] = {
                            {c * uv.scale.x, -s * uv.scale.x, s * uv.scale.y, c * uv.scale.y},
                            glm::vec4(uv.offset, 0.0f, 0.0f)};
                    }
                const size_t index = instance.materialOffset + material.gpuIndex;
                std::memcpy(mapped + index * sizeof(gpu), &gpu, sizeof(gpu));
            }
    vkUnmapMemory(context_.device, materialBuffer_.memory);
}

void Renderer::prepareReflections(GpuScene& scene, std::span<const ModelInstance> instances,
                                  bool enabled)
{
    auto& history = reflections_;
    if (!enabled || instances.empty())
    {
        if (history.current.attachment)
            destroyReflections();
        return;
    }

    if (!history.current.attachment)
    {
        // Like Filament, omit the four coarsest levels but keep up to four on small targets.
        const uint32_t levels = std::bit_width(std::max(sceneExtent_.width, sceneExtent_.height));
        history.mipLevels = levels > 8 ? levels - 4 : std::min(levels, 4u);
        constexpr auto usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                               VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        for (auto* target : {&history.current, &history.previous})
        {
            target->image = context_.createImage(sceneExtent_, hdrFormat, usage,
                                                 VK_IMAGE_ASPECT_COLOR_BIT, history.mipLevels);
            VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            view.image = target->image.handle;
            view.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view.format = hdrFormat;
            view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            checkVk(vkCreateImageView(context_.device, &view, nullptr, &target->attachment),
                    "Create HDR attachment view");
        }
    }

    // A camera cut or a different set of models makes reprojection unreliable.
    const bool sameScene = std::ranges::equal(history.models, instances, {}, {},
                                              [](const ModelInstance& i)
                                              {
                                                  return i.model.id;
                                              });
    const bool cameraCut =
        glm::dot(history.forward, glm::vec3(scene.cameraDepth)) < 0.707f ||
        glm::distance(history.position, glm::vec3(scene.cameraPosition)) > settings.ssrMaxDistance;
    if (sameScene && !cameraCut)
    {
        scene.previousViewProjection = history.viewProjection;
        scene.worldFromClip = glm::inverse(scene.viewProjection);
        scene.ssrParams = {settings.ssrThickness, settings.ssrBias, settings.ssrMaxDistance,
                           std::max(settings.ssrStride, 1.0f)};
    }
}

void Renderer::destroyReflections()
{
    for (auto* target : {&reflections_.current, &reflections_.previous})
    {
        vkDestroyImageView(context_.device, target->attachment, nullptr);
        context_.destroyImage(target->image);
    }
    reflections_ = {};
}

void Renderer::destroyRenderTargets()
{
    texturePool_.clear();
    destroyReflections();
    context_.destroyImage(transmissionBackground_);
    sceneExtent_ = {};
}
