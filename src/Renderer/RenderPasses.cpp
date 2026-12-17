#include "Renderer.h"
#include "ShaderTypes.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace
{
constexpr uint32_t meteringGroups = 512;
constexpr size_t exposureReadbackBytes = meteringGroups * sizeof(glm::vec2);
} // namespace

void Renderer::prepareFilter(ScreenFilter& filter, PipelineType type, VkImageView source,
                             VkSampler sampler)
{
    if (filter.images[0].view)
        return;
    constexpr auto usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    const auto format = type == PipelineType::Ssao ? aoFormat : hdrFormat;
    for (auto& image : filter.images)
        image = context_.createImage(halfExtent_, format, usage, VK_IMAGE_ASPECT_COLOR_BIT);
    writeSampledImage(filter.sets[0], 0, source, sampler);
    for (size_t i = 0; i < filter.images.size(); ++i)
        writeSampledImage(filter.sets[i + 1], 0, filter.images[i].view, clampSampler_);
    if (!filter.pipeline)
        createPipeline(type);
}

void Renderer::prepareSsao()
{
    if (!aoDepth_.view)
        aoDepth_ = context_.createImage(halfExtent_, depthFormat_,
                                        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                            VK_IMAGE_USAGE_SAMPLED_BIT,
                                        VK_IMAGE_ASPECT_DEPTH_BIT);
    prepareFilter(ssao_, PipelineType::Ssao, aoDepth_.view, shadowSampler_);
}

void Renderer::preparePicking(const RenderQueue& draws)
{
    if (!pickingDepth_.view)
        pickingDepth_ = context_.createImage(sceneExtent_, depthFormat_,
                                             VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                                             VK_IMAGE_ASPECT_DEPTH_BIT);
    if (!pickingPipelines_.front())
        createPipeline(PipelineType::Picking);
    if (draws.pickPixel && !pickReadback_.handle)
        pickReadback_ = context_.createBuffer(sizeof(uint32_t), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                              VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                  VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
}

void Renderer::preparePostprocess(bool bloom)
{
    if (bloom)
        prepareFilter(bloom_, PipelineType::Bloom, hdrColor_.view, clampSampler_);
    const auto view = bloom ? bloom_.images[0].view : hdrColor_.view;
    if (view != boundBloomView_)
    {
        writeSampledImage(postprocessSet_, 2, view, clampSampler_);
        boundBloomView_ = view;
    }
}

void Renderer::recordGeometry(std::span<const DrawItem> draws, PipelineType type, int shadowView,
                              VkPipeline opaqueDepth)
{
    if (draws.empty())
        return;
    const bool transparent = type == PipelineType::Transparent;
    const auto& pipelines = geometryPipelines(type);
    vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout_, 1, 1,
                            &jointSet_, 0, nullptr);
    VkPipeline boundPipeline = VK_NULL_HANDLE;
    const ModelResources* boundModel = nullptr;
    VkDescriptorSet boundDescriptor{};
    VkCullModeFlags boundCull = VK_CULL_MODE_FLAG_BITS_MAX_ENUM;
    VkFrontFace boundWinding = VK_FRONT_FACE_MAX_ENUM;
    for (const auto& item : draws)
    {
        const auto& instance = *item.instance;
        const auto& part = *item.part;
        const auto& source = *instance.source;
        const auto& model = models_[source.model.index];
        const auto& material = model.materials[part.materialIndex];
        const auto& values = instance.materials[part.materialIndex];
        const auto materialIndex = values.gpuIndex ? instance.materialOffset + values.gpuIndex : 0;
        const bool skinned = part.skin != noSkin;
        const auto transform = skinned ? source.transform : source.nodeTransform(part.node);
        const float determinant = glm::determinant(glm::mat3(transform));
        if (!std::isfinite(determinant))
            continue;
        const bool depthOnly = opaqueDepth && material.alphaMode == AlphaMode::Opaque &&
                               part.topology == PrimitiveTopology::Triangles;
        const auto topology = static_cast<size_t>(part.topology);
        auto pipeline = depthOnly ? opaqueDepth : pipelines[topology];
        // Index zero uses default material extensions. Animated UVs also need the full path.
        if (type == PipelineType::Mesh && materialIndex == 0)
            pipeline = material.alphaMode == AlphaMode::Mask ? maskedPipelines_[topology]
                                                             : standardPipelines_[topology];
        if (pipeline != boundPipeline)
        {
            vkCmdBindPipeline(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            boundPipeline = pipeline;
        }
        // Cube projections omit the screen Y flip. A mirrored node also reverses winding.
        const bool clockwise = (shadowView >= 0) != (determinant < 0.0f);
        if (&model != boundModel)
        {
            const VkDeviceSize offset = 0;
            vkCmdBindVertexBuffers(commandBuffer_, 0, 1, &model.vertices.handle, &offset);
            vkCmdBindIndexBuffer(commandBuffer_, model.indices.handle, 0, VK_INDEX_TYPE_UINT32);
            boundModel = &model;
        }
        const VkCullModeFlags cull = material.doubleSided && values.advanced.transmission.y == 0.0f
                                         ? VK_CULL_MODE_NONE
                                         : VK_CULL_MODE_BACK_BIT;
        if (cull != boundCull)
        {
            vkCmdSetCullMode(commandBuffer_, cull);
            boundCull = cull;
        }
        const auto descriptor = model.sets[part.materialIndex];
        if (descriptor != boundDescriptor)
        {
            vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    pipelineLayout_, 0, 1, &descriptor, 0, nullptr);
            boundDescriptor = descriptor;
        }
        float alphaCutoff = material.alphaMode == AlphaMode::Mask ? values.alphaCutoff : -1.0f;
        // A blended pixel has no unique owner. Pick the nearest non-negligible layer.
        if (type == PipelineType::Picking && material.alphaMode == AlphaMode::Blend)
            alphaCutoff = 0.01f;
        const DrawConstants constants{
            transform,
            values.baseColorFactor,
            glm::vec4(values.normalScale, values.metallicFactor, values.roughnessFactor,
                      settings.ambientOcclusion ? values.occlusionStrength : 0.0f),
            values.emissiveFactor * values.emissiveStrength *
                (settings.emissive ? settings.emissiveStrength : 0.0f),
            skinned ? instance.jointOffset + part.skin : 0,
            alphaCutoff,
            type == PipelineType::Picking ? static_cast<int32_t>(instance.objectId) : shadowView,
            (transparent ? blendFlag : 0) | (material.unlit ? unlitFlag : 0) |
                (part.flatMorphNormals ? flatMorphNormalsFlag : 0) |
                (part.deriveTangent ? deriveTangentFlag : 0) |
                (part.topology != PrimitiveTopology::Triangles ? nonTriangleFlag : 0) |
                (!part.hasNormals ? noNormalsFlag : 0) | (values.animatedUv ? animatedUvFlag : 0) |
                (model.environment.view ? authoredIblFlag : 0) |
                (model.textures[material.textures[NormalSlot].image].format ==
                         VK_FORMAT_BC5_UNORM_BLOCK
                     ? bc5NormalFlag
                     : 0) |
                (materialIndex << materialIndexShift),
            part.morphCount
                ? instance.morphOffset + source.model.scene->nodes[part.node].morphOffset
                : 0};
        vkCmdPushConstants(commandBuffer_, pipelineLayout_,
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(constants), &constants);
        const auto winding = clockwise ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
        if (winding != boundWinding)
        {
            vkCmdSetFrontFace(commandBuffer_, winding);
            boundWinding = winding;
        }
        vkCmdDrawIndexed(commandBuffer_, part.indexCount, part.instanceCount, part.firstIndex,
                         part.vertexOffset, part.firstInstance);
        ++profiler_.current.meshDraws;
        if (part.topology == PrimitiveTopology::Triangles)
            profiler_.current.triangles += uint64_t(part.indexCount / 3) * part.instanceCount;
    }
}

void Renderer::recordDepth(std::span<const DrawItem> draws, DepthPass type,
                           std::span<const glm::mat4> projections)
{
    const bool camera = type == DepthPass::Camera;
    const bool sun = type == DepthPass::Directional;
    const bool point = type == DepthPass::Point, spot = type == DepthPass::Spot;
    const auto extent = camera ? halfExtent_ : (point || spot) ? pointShadowExtent : shadowExtent;
    const uint32_t layers = camera ? 1u : static_cast<uint32_t>(projections.size());
    VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    barrier.dstStageMask =
        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = camera  ? aoDepth_.handle
                    : spot  ? spotShadowMap_.handle
                    : point ? pointShadowMap_.handle
                            : shadowMap_.handle;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, layers};
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(commandBuffer_, &dependency);

    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    depth.clearValue.depthStencil = {camera ? 0.0f : 1.0f, 0};
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea.extent = extent;
    rendering.layerCount = 1;
    rendering.pDepthAttachment = &depth;
    const VkViewport viewport{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, extent};
    vkCmdSetViewport(commandBuffer_, 0, 1, &viewport);
    vkCmdSetScissor(commandBuffer_, 0, 1, &scissor);
    vkCmdSetDepthCompareOp(commandBuffer_, camera ? VK_COMPARE_OP_GREATER : VK_COMPARE_OP_LESS);
    std::vector<DrawItem> visibleCasters;
    for (uint32_t layer = 0; layer < layers; ++layer)
    {
        // The opaque list is already camera-culled. Shadows need per-light culling.
        auto visible = draws;
        int depthView = cameraDepthView;
        depth.imageView = aoDepth_.view;
        if (!camera)
        {
            visibleCasters.clear();
            DrawCuller lightCull{projections[layer]};
            if (sun)
                lightCull.casterPlanes = shadowCache_.casterPlanes(layer);
            for (const auto& caster : draws)
                if (lightCull.visible(*caster.instance->source, *caster.part))
                    visibleCasters.push_back(caster);
            visible = visibleCasters;
            depth.imageView = spot    ? spotShadowMap_.view
                              : point ? pointShadowFaces_[layer]
                                      : shadowLayers_[layer];
            depthView = spot ? spotShadowView : point ? int(layer) : -1 - int(layer);
        }
        vkCmdBeginRendering(commandBuffer_, &rendering);
        recordGeometry(visible, PipelineType::Depth, depthView,
                       sun ? opaqueSunDepth_ : VK_NULL_HANDLE);
        vkCmdEndRendering(commandBuffer_);
    }

    barrier.oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    barrier.newLayout = camera ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                               : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    barrier.srcStageMask =
        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    vkCmdPipelineBarrier2(commandBuffer_, &dependency);
}

void Renderer::recordPicking(const RenderQueue& draws)
{
    // Single-sample visibility, independent of the scene's MSAA and depth buffer.
    VkRenderingAttachmentInfo ids{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    ids.imageView = objectIds_.view;
    ids.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ids.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; // Zero is background.
    ids.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageView = pickingDepth_.view;
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.clearValue.depthStencil.depth = 0.0f;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea.extent = sceneExtent_;
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &ids;
    rendering.pDepthAttachment = &depth;
    // Without an outline only the clicked pixel needs rasterization.
    if (!draws.selectedId && draws.pickPixel)
    {
        rendering.renderArea = {{draws.pickPixel->x, draws.pickPixel->y}, {1, 1}};
        vkCmdSetScissor(commandBuffer_, 0, 1, &rendering.renderArea);
    }
    vkCmdBeginRendering(commandBuffer_, &rendering);
    recordGeometry(draws.opaque, PipelineType::Picking);
    recordGeometry(draws.transmissive, PipelineType::Picking);
    recordGeometry(draws.blended, PipelineType::Picking);
    vkCmdEndRendering(commandBuffer_);
}

void Renderer::recordPickCopy(VkOffset2D pixel)
{
    VkImageMemoryBarrier2 image{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    image.image = objectIds_.handle;
    image.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    image.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    image.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    image.srcStageMask =
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    image.srcAccessMask =
        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    image.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    image.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    image.srcQueueFamilyIndex = image.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &image;
    vkCmdPipelineBarrier2(commandBuffer_, &dependency);

    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageOffset = {pixel.x, pixel.y, 0};
    copy.imageExtent = {1, 1, 1};
    vkCmdCopyImageToBuffer(commandBuffer_, objectIds_.handle, image.newLayout, pickReadback_.handle,
                           1, &copy);

    VkBufferMemoryBarrier2 buffer{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
    buffer.buffer = pickReadback_.handle;
    buffer.size = sizeof(uint32_t);
    buffer.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    buffer.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    buffer.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    buffer.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    buffer.srcQueueFamilyIndex = buffer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    dependency.imageMemoryBarrierCount = 0;
    dependency.bufferMemoryBarrierCount = 1;
    dependency.pBufferMemoryBarriers = &buffer;
    vkCmdPipelineBarrier2(commandBuffer_, &dependency);
}

std::optional<uint32_t> Renderer::takePickResult()
{
    if (!std::exchange(pickPending_, false))
        return {};
    // The editor consumes the result before mutating the next frame's scene.
    checkVk(vkWaitForFences(context_.device, 1, &frameFence_, VK_TRUE, UINT64_MAX),
            "Wait for picking");
    void* mapped;
    checkVk(vkMapMemory(context_.device, pickReadback_.memory, 0, sizeof(uint32_t), 0, &mapped),
            "Map picking result");
    uint32_t id;
    std::memcpy(&id, mapped, sizeof(id));
    vkUnmapMemory(context_.device, pickReadback_.memory);
    return id;
}

void Renderer::updateColorLut()
{
    if (colorLut_.handle && lutWhiteBalance_ == settings.whiteBalance)
        return;

    constexpr auto size = ColorGrading::lutSize;
    const auto lut = ColorGrading::makeLut(settings.whiteBalance);
    auto image =
        context_.uploadImage(lut.data(), {size, size}, hdrFormat, lut.size() * sizeof(uint64_t), 1,
                             commandBuffer_, frameFence_, {}, size);
    writeSampledImage(postprocessSet_, 4, image.view, clampSampler_);
    context_.destroyImage(colorLut_);
    colorLut_ = image;
    lutWhiteBalance_ = settings.whiteBalance;
}

void Renderer::createExposureMeter()
{
    meteringPipeline_ =
        context_.createComputePipeline(postprocessPipelineLayout_, "exposure_metering.compute.spv");
    exposureReadback_ = context_.createBuffer(
        exposureReadbackBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    checkVk(vkMapMemory(context_.device, exposureReadback_.memory, 0, exposureReadbackBytes, 0,
                        &exposureMapped_),
            "Map exposure readback");
    const VkDescriptorBufferInfo buffer{exposureReadback_.handle, 0, exposureReadbackBytes};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = postprocessSet_;
    write.dstBinding = 5;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    write.pBufferInfo = &buffer;
    vkUpdateDescriptorSets(context_.device, 1, &write, 0, nullptr);
}

void Renderer::updateExposure(bool enabled)
{
    const bool sampleReady = std::exchange(exposurePending_, false);
    if (!enabled)
    {
        exposure_.reset();
        return;
    }
    if (!sampleReady)
        return;

    // The frame fence has completed. Finish the reduction without another GPU wait.
    std::array<glm::vec2, meteringGroups> partials;
    std::memcpy(partials.data(), exposureMapped_, exposureReadbackBytes);
    glm::dvec2 total(0.0);
    for (const auto& partial : partials)
        total += glm::dvec2(partial);
    if (total.y > 0.0)
        exposure_.meter(static_cast<float>(total.x / total.y), glfwGetTime());
}

void Renderer::recordExposureMeter()
{
    vkCmdBindPipeline(commandBuffer_, VK_PIPELINE_BIND_POINT_COMPUTE, meteringPipeline_);
    vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_COMPUTE,
                            postprocessPipelineLayout_, 0, 1, &postprocessSet_, 0, nullptr);
    vkCmdDispatch(commandBuffer_, meteringGroups, 1, 1);

    VkBufferMemoryBarrier2 readback{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
    readback.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    readback.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    readback.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    readback.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    readback.srcQueueFamilyIndex = readback.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    readback.buffer = exposureReadback_.handle;
    readback.size = exposureReadbackBytes;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.bufferMemoryBarrierCount = 1;
    dependency.pBufferMemoryBarriers = &readback;
    vkCmdPipelineBarrier2(commandBuffer_, &dependency);
}

void Renderer::recordFilter(const ScreenFilter& filter, glm::vec4 parameters)
{
    const VkViewport viewport{0.0f, 0.0f, float(halfExtent_.width), float(halfExtent_.height),
                              0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, halfExtent_};
    vkCmdSetViewport(commandBuffer_, 0, 1, &viewport);
    vkCmdSetScissor(commandBuffer_, 0, 1, &scissor);
    vkCmdBindPipeline(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, filter.pipeline);
    const glm::vec2 texel{1.0f / float(halfExtent_.width), 1.0f / float(halfExtent_.height)};
    // The first pass produces image 0. Blur horizontally into 1, then vertically back into 0.
    const std::array filters{parameters, glm::vec4(texel.x, 0, 0, 0), glm::vec4(0, texel.y, 0, 0)};
    for (uint32_t pass = 0; pass < filters.size(); ++pass)
    {
        const auto& target = filter.images[pass % 2];
        VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        barrier.oldLayout =
            pass < 2 ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = target.handle;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependency.imageMemoryBarrierCount = 1;
        dependency.pImageMemoryBarriers = &barrier;
        vkCmdPipelineBarrier2(commandBuffer_, &dependency);

        VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        color.imageView = target.view;
        color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
        rendering.renderArea.extent = halfExtent_;
        rendering.layerCount = 1;
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachments = &color;
        vkCmdBeginRendering(commandBuffer_, &rendering);
        vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                filterPipelineLayout_, 0, 1, &filter.sets[pass], 0, nullptr);
        vkCmdPushConstants(commandBuffer_, filterPipelineLayout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(glm::vec4), &filters[pass]);
        vkCmdDraw(commandBuffer_, 3, 1, 0, 0);
        vkCmdEndRendering(commandBuffer_);

        barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        vkCmdPipelineBarrier2(commandBuffer_, &dependency);
    }
}

void Renderer::recordTransmissionBackground()
{
    const uint32_t mipLevels = std::bit_width(std::max(sceneExtent_.width, sceneExtent_.height));
    if (!transmissionBackground_.handle)
    {
        transmissionBackground_ =
            context_.createImage(sceneExtent_, hdrFormat,
                                 VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                     VK_IMAGE_USAGE_SAMPLED_BIT,
                                 VK_IMAGE_ASPECT_COLOR_BIT, mipLevels);
        writeSampledImage(transmissionSets_[1], 0, transmissionBackground_.view,
                          transmissionSampler_);
    }

    VkImageMemoryBarrier2 source{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    source.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    source.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    source.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    source.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    source.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    source.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    source.srcQueueFamilyIndex = source.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    source.image = hdrColor_.handle;
    source.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    auto target = source;
    target.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    target.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    target.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    target.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    target.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    target.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    target.image = transmissionBackground_.handle;
    target.subresourceRange.levelCount = mipLevels;
    const std::array copyBarriers{source, target};
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.imageMemoryBarrierCount = static_cast<uint32_t>(copyBarriers.size());
    dependency.pImageMemoryBarriers = copyBarriers.data();
    vkCmdPipelineBarrier2(commandBuffer_, &dependency);
    const VkImageSubresourceLayers layer{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    const VkImageCopy copy{layer, {}, layer, {}, {sceneExtent_.width, sceneExtent_.height, 1}};
    vkCmdCopyImage(commandBuffer_, hdrColor_.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   transmissionBackground_.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    context_.generateMipmaps(transmissionBackground_, sceneExtent_, 1, mipLevels, commandBuffer_);

    source.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    source.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    source.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    source.dstAccessMask =
        VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    std::swap(source.oldLayout, source.newLayout);
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &source;
    vkCmdPipelineBarrier2(commandBuffer_, &dependency);
}

void Renderer::recordForward(const RenderQueue& draws, bool ssao)
{
    const bool hasTransmission = draws.needsTransmissionBackground;
    const bool picking = draws.needsPicking();
    VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    // Discard old HDR contents after the preceding postprocess sampling has finished.
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = hdrColor_.handle;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    // HDR and depth images are shared safely with one frame submission in flight.
    VkImageMemoryBarrier2 depthBarrier = barrier;
    depthBarrier.image = depth_.handle;
    depthBarrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depthBarrier.srcStageMask =
        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    depthBarrier.srcAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    depthBarrier.dstStageMask = depthBarrier.srcStageMask;
    depthBarrier.dstAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                 VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    depthBarrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    VkImageMemoryBarrier2 msaaBarrier = barrier;
    msaaBarrier.image = msaaColor_.handle;
    msaaBarrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    msaaBarrier.srcAccessMask =
        VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    auto idBarrier = barrier;
    idBarrier.image = objectIds_.handle;
    if (!picking)
    {
        // Keep the integer texture descriptor valid even when the outline is disabled.
        idBarrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        idBarrier.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        idBarrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    }
    std::array<VkImageMemoryBarrier2, 5> barriers{barrier, depthBarrier, idBarrier};
    uint32_t barrierCount = 3;
    if (msaaColor_.handle)
        barriers[barrierCount++] = msaaBarrier;
    if (picking)
    {
        auto pickDepthBarrier = depthBarrier;
        pickDepthBarrier.image = pickingDepth_.handle;
        barriers[barrierCount++] = pickDepthBarrier;
    }
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.imageMemoryBarrierCount = barrierCount;
    dependency.pImageMemoryBarriers = barriers.data();
    vkCmdPipelineBarrier2(commandBuffer_, &dependency);

    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    color.imageView = msaaColor_.view ? msaaColor_.view : hdrColor_.view;
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.clearValue.color = {{0.0f, 0.0f, 0.0f, 1.0f}};
    if (sceneSamples_ != VK_SAMPLE_COUNT_1_BIT)
    {
        color.storeOp =
            hasTransmission ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
        color.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
        color.resolveImageView = hdrColor_.view;
        color.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }
    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageView = depth_.view;
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp =
        hasTransmission ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth.clearValue.depthStencil = {0.0f, 0};
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea.extent = sceneExtent_;
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &color;
    rendering.pDepthAttachment = &depth;
    vkCmdBeginRendering(commandBuffer_, &rendering);
    const VkViewport viewport{
        0.0f, 0.0f, static_cast<float>(sceneExtent_.width), static_cast<float>(sceneExtent_.height),
        0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, sceneExtent_};
    vkCmdSetViewport(commandBuffer_, 0, 1, &viewport);
    vkCmdSetScissor(commandBuffer_, 0, 1, &scissor);
    // Bind valid fallback textures even when a shader branch skips sampling.
    const std::array screenSets{transmissionSets_[0], ssao ? ssao_.sets[1] : transmissionSets_[0]};
    vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout_, 2, 2,
                            screenSets.data(), 0, nullptr);
    recordGeometry(draws.opaque, PipelineType::Mesh);
    const bool transparent = hasTransmission || !draws.blended.empty();
    if (transparent)
        profiler_.endPass(commandBuffer_, "Opaque");
    if (hasTransmission)
    {
        vkCmdEndRendering(commandBuffer_);
        recordTransmissionBackground();

        // Preserve the per-sample color and depth when reopening the HDR pass.
        VkMemoryBarrier2 resume{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        resume.srcStageMask = resume.dstStageMask =
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT |
            VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
            VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
        resume.srcAccessMask =
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        resume.dstAccessMask = resume.srcAccessMask | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT |
                               VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
        VkDependencyInfo resumeRendering{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        resumeRendering.memoryBarrierCount = 1;
        resumeRendering.pMemoryBarriers = &resume;
        vkCmdPipelineBarrier2(commandBuffer_, &resumeRendering);
        color.loadOp = depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        if (sceneSamples_ != VK_SAMPLE_COUNT_1_BIT)
            color.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depth.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        vkCmdBeginRendering(commandBuffer_, &rendering);
        vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout_, 2,
                                1, &transmissionSets_[1], 0, nullptr);
        recordGeometry(draws.transmissive, PipelineType::Mesh);
    }
    recordGeometry(draws.blended, PipelineType::Transparent);
    vkCmdEndRendering(commandBuffer_);
    profiler_.endPass(commandBuffer_, transparent ? "Transparent" : "Opaque");
}

void Renderer::preparePostprocessInputs(uint32_t imageIndex, bool picking, bool meterExposure)
{
    VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = hdrColor_.handle;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    // Make the completed HDR scene readable, and acquire the swapchain color attachment.
    barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    VkImageMemoryBarrier2 swapchainBarrier = barrier;
    swapchainBarrier.image = images_[imageIndex];
    swapchainBarrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    swapchainBarrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    swapchainBarrier.srcAccessMask = 0;
    swapchainBarrier.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    swapchainBarrier.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    auto idBarrier = barrier;
    idBarrier.image = objectIds_.handle;
    if (meterExposure)
        barrier.dstStageMask |= VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    const std::array postprocessBarriers{barrier, swapchainBarrier, idBarrier};
    dependency.imageMemoryBarrierCount = picking ? 3 : 2;
    dependency.pImageMemoryBarriers = postprocessBarriers.data();
    vkCmdPipelineBarrier2(commandBuffer_, &dependency);
}

void Renderer::recordPostprocess(uint32_t imageIndex, const RenderQueue& draws, VkRect2D region,
                                 const std::function<void(VkCommandBuffer)>& overlay)
{
    const VkViewport output{float(region.offset.x),
                            float(region.offset.y),
                            float(region.extent.width),
                            float(region.extent.height),
                            0.0f,
                            1.0f};
    vkCmdSetViewport(commandBuffer_, 0, 1, &output);
    vkCmdSetScissor(commandBuffer_, 0, 1, &region);
    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.imageView = views_[imageIndex];
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.clearValue.color = {{0.0f, 0.0f, 0.0f, 1.0f}};
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &color;
    rendering.renderArea.extent = extent_;
    vkCmdBeginRendering(commandBuffer_, &rendering);
    vkCmdBindPipeline(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, postprocessPipeline_);
    vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            postprocessPipelineLayout_, 0, 1, &postprocessSet_, 0, nullptr);
    vkCmdDraw(commandBuffer_, 3, 1, 0, 0);
    if (overlay)
    {
        profiler_.endPass(commandBuffer_, "Post-process");
        overlay(commandBuffer_);
    }
    vkCmdEndRendering(commandBuffer_);

    if (draws.pickPixel)
        recordPickCopy({draws.pickPixel->x, draws.pickPixel->y});

    VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    barrier.image = images_[imageIndex];
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_NONE;
    barrier.dstAccessMask = VK_ACCESS_2_NONE;
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(commandBuffer_, &dependency);
    profiler_.endPass(commandBuffer_, overlay ? "Editor UI" : "Post-process");
}

void Renderer::recordFrame(uint32_t imageIndex, const RenderQueue& draws, VkRect2D region,
                           bool bloom, bool meterExposure, glm::vec4 aoProjection,
                           const ShadowUpdates& shadows,
                           const std::function<void(VkCommandBuffer)>& overlay)
{
    checkVk(vkResetCommandBuffer(commandBuffer_, 0), "Reset command buffer");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    checkVk(vkBeginCommandBuffer(commandBuffer_, &begin), "Begin command buffer");
    profiler_.beginGpu(commandBuffer_);

    if (!shadows.sun.empty())
    {
        recordDepth(draws.shadowCasters, DepthPass::Directional, shadows.sun);
        profiler_.endPass(commandBuffer_, "Sun shadows");
    }
    if (!shadows.local.empty())
    {
        recordDepth(draws.shadowCasters, shadows.localType, shadows.local);
        profiler_.endPass(commandBuffer_, "Local shadows");
    }
    // A zero projection disables both the depth and filter passes.
    const bool ssao = aoProjection.w > 0.0f;
    if (ssao)
    {
        recordDepth(draws.opaque, DepthPass::Camera);
        profiler_.endPass(commandBuffer_, "Depth");
        recordFilter(ssao_, aoProjection);
        profiler_.endPass(commandBuffer_, "SSAO");
    }

    recordForward(draws, ssao);
    const bool picking = draws.needsPicking();
    if (picking)
    {
        recordPicking(draws);
        profiler_.endPass(commandBuffer_, "Picking");
    }

    preparePostprocessInputs(imageIndex, picking, meterExposure);
    if (meterExposure)
    {
        recordExposureMeter();
        profiler_.endPass(commandBuffer_, "Metering");
    }
    if (bloom)
    {
        recordFilter(bloom_, {0, 0, settings.bloomThreshold, 1});
        profiler_.endPass(commandBuffer_, "Bloom");
    }
    recordPostprocess(imageIndex, draws, region, overlay);
    checkVk(vkEndCommandBuffer(commandBuffer_), "End command buffer");
}
