#include "ColorGrading.h"
#include "FrameGraph.h"
#include "Renderer.h"
#include "ShaderTypes.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <bit>
#include <cstring>

namespace
{
constexpr uint32_t meteringGroups = 512;
constexpr size_t exposureReadbackBytes = meteringGroups * sizeof(glm::vec2);
} // namespace

void Renderer::preparePicking(const RenderQueue& draws)
{
    if (!pickingPipelines_.front())
        createPipeline(PipelineType::Picking);
    if (draws.pickPixel && !pickReadback_.handle)
        pickReadback_ = context_.createBuffer(sizeof(uint32_t), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                              VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                  VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
}

void Renderer::recordGeometry(std::span<const DrawItem> draws, PipelineType type, int shadowView,
                              VkPipeline opaqueDepth)
{
    if (draws.empty())
        return;
    const bool transparent = type == PipelineType::Transparent;
    const auto& pipelines = geometryPipelines(type);
    const auto* bindlessPipelines = type == PipelineType::Mesh      ? &bindlessPipelines_
                                    : type == PipelineType::Surface ? &bindlessSurfacePipelines_
                                                                    : nullptr;
    vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout_, 1, 1,
                            &frameSet_, 0, nullptr);
    VkPipeline boundPipeline = VK_NULL_HANDLE;
    const ModelResources* boundModel = nullptr;
    VkDescriptorSet boundDescriptor{}, boundTable{};
    VkCullModeFlags boundCull = VK_CULL_MODE_FLAG_BITS_MAX_ENUM;
    VkFrontFace boundWinding = VK_FRONT_FACE_MAX_ENUM;
    while (!draws.empty())
    {
        const auto& item = draws.front();
        const auto& renderable = *item.renderable;
        // Only the camera queue has indirect batches. Shadow queues stay direct.
        const auto count = type == PipelineType::Mesh ? item.forwardCount : item.depthCount;
        const bool indirect = count != 0;
        const bool bindless = bindlessPipelines && indirect && renderable.supportsBindless();
        const auto& instance = *renderable.instance;
        const auto& part = *renderable.part;
        const auto& source = *instance.source;
        const auto& model = models_[source.model.index];
        const auto& material = model.materials[part.materialIndex];
        const auto& values = instance.materials[part.materialIndex];
        const auto materialIndex = values.gpuIndex ? instance.materialOffset + values.gpuIndex : 0;
        const bool skinned = part.skin != noSkin;
        const bool depthOnly = opaqueDepth && material.alphaMode == AlphaMode::Opaque &&
                               part.topology == PrimitiveTopology::Triangles;
        const auto topology = static_cast<size_t>(part.topology);
        auto pipeline = depthOnly ? opaqueDepth : pipelines[topology];
        // Index zero uses default material extensions. Animated UVs also need the full path.
        if (bindless)
        {
            pipeline = (*bindlessPipelines)[topology];
            if (model.materialTable != boundTable)
            {
                boundTable = model.materialTable;
                vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        pipelineLayout_, 4, 1, &boundTable, 0, nullptr);
            }
        }
        else if (type == PipelineType::Mesh && materialIndex == 0)
            pipeline = material.alphaMode == AlphaMode::Mask ? maskedPipelines_[topology]
                                                             : standardPipelines_[topology];
        if (pipeline != boundPipeline)
        {
            vkCmdBindPipeline(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            boundPipeline = pipeline;
        }
        // Cube projections omit the screen Y flip. A mirrored node also reverses winding.
        const bool clockwise = (shadowView >= 0) != renderable.mirrored;
        if (&model != boundModel)
        {
            const VkDeviceSize offset = 0;
            vkCmdBindVertexBuffers(commandBuffer_, 0, 1, &model.vertices.handle, &offset);
            vkCmdBindIndexBuffer(commandBuffer_, model.indices.handle, 0, VK_INDEX_TYPE_UINT32);
            boundModel = &model;
        }
        const VkCullModeFlags cull =
            renderable.doubleSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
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
        DrawConstants constants{
            renderable.transform,
            values.baseColorFactor,
            glm::vec4(values.normalScale, values.metallicFactor, values.roughnessFactor,
                      settings.ambientOcclusion ? values.occlusionStrength : 0.0f),
            values.emissiveFactor * values.emissiveStrength *
                (settings.emissive ? settings.emissiveStrength : 0.0f),
            skinned ? instance.jointOffset + part.skin : 0,
            alphaCutoff,
            type == PipelineType::Picking ? static_cast<int32_t>(instance.objectId) : shadowView,
            (indirect ? indirectFlag : 0) | (transparent ? blendFlag : 0) |
                (material.unlit ? unlitFlag : 0) |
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
        if (bindless)
        {
            // Only the editor multipliers are shared by the whole material batch.
            constants.materialParams.w = settings.ambientOcclusion ? 1.0f : 0.0f;
            constants.emissiveFactor =
                glm::vec3(settings.emissive ? settings.emissiveStrength : 0.0f);
        }
        vkCmdPushConstants(commandBuffer_, pipelineLayout_,
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(constants), &constants);
        const auto winding = clockwise ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
        if (winding != boundWinding)
        {
            vkCmdSetFrontFace(commandBuffer_, winding);
            boundWinding = winding;
        }
        if (indirect)
        {
            constexpr auto stride = sizeof(VkDrawIndexedIndirectCommand);
            const auto compact =
                type == PipelineType::Mesh ? item.forwardCompact : item.depthCompact;
            if (compact)
            {
                const auto buffer = culling_.commands.handle;
                vkCmdDrawIndexedIndirectCount(commandBuffer_, buffer, (compact + 1) * stride,
                                              buffer, compact * stride, count, stride);
                ++profiler_.current.meshDraws;
            }
            else
            {
                for (uint32_t offset = 0; offset < count;)
                {
                    const auto size = std::min(count - offset, context_.maxIndirectDraws);
                    vkCmdDrawIndexedIndirect(commandBuffer_, culling_.commands.handle,
                                             (item.firstCommand + offset) * stride, size, stride);
                    ++profiler_.current.meshDraws;
                    offset += size;
                }
            }
            draws = draws.subspan(count);
        }
        else
        {
            ++profiler_.current.meshDraws;
            vkCmdDrawIndexed(commandBuffer_, part.indexCount, part.instanceCount, part.firstIndex,
                             part.vertexOffset, part.firstInstance);
            if (part.topology == PrimitiveTopology::Triangles)
                profiler_.current.triangles += uint64_t(part.indexCount / 3) * part.instanceCount;
            draws = draws.subspan(1);
        }
    }
}

void Renderer::recordDepth(std::span<const DrawItem> draws, DepthPass type, uint32_t layer,
                           VkImageView cameraDepth, VkImageView surface)
{
    const bool camera = type == DepthPass::Camera;
    const bool sun = type == DepthPass::Directional;
    const bool point = type == DepthPass::Point, spot = type == DepthPass::Spot;
    const auto extent = camera ? halfExtent_ : (point || spot) ? pointShadowExtent : shadowExtent;
    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    depth.clearValue.depthStencil = {camera ? 0.0f : 1.0f, 0};
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea.extent = extent;
    rendering.layerCount = 1;
    rendering.pDepthAttachment = &depth;
    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    if (surface)
    {
        color.imageView = surface;
        color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachments = &color;
    }
    const VkViewport viewport{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, extent};
    vkCmdSetViewport(commandBuffer_, 0, 1, &viewport);
    vkCmdSetScissor(commandBuffer_, 0, 1, &scissor);
    vkCmdSetDepthCompareOp(commandBuffer_, camera ? VK_COMPARE_OP_GREATER : VK_COMPARE_OP_LESS);
    depth.imageView = camera  ? cameraDepth
                      : spot  ? spotShadowMap_.view
                      : point ? pointShadowFaces_[layer]
                              : shadowLayers_[layer];
    const int depthView = camera  ? cameraDepthView
                          : spot  ? spotShadowView
                          : point ? int(layer)
                                  : -1 - int(layer);
    vkCmdBeginRendering(commandBuffer_, &rendering);
    recordGeometry(draws, surface ? PipelineType::Surface : PipelineType::Depth, depthView,
                   sun ? opaqueSunDepth_ : VK_NULL_HANDLE);
    vkCmdEndRendering(commandBuffer_);
}

void Renderer::recordPicking(const RenderQueue& draws, VkImageView idsView, VkImageView depthView)
{
    // Single-sample visibility, independent of the scene's MSAA and depth buffer.
    VkRenderingAttachmentInfo ids{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    ids.imageView = idsView;
    ids.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ids.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; // Zero is background.
    ids.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageView = depthView;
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
    const VkViewport viewport{0, 0, float(sceneExtent_.width), float(sceneExtent_.height), 0, 1};
    vkCmdSetViewport(commandBuffer_, 0, 1, &viewport);
    // Without an outline only the clicked pixel needs rasterization.
    if (!draws.selectedId && draws.pickPixel)
    {
        rendering.renderArea = {{draws.pickPixel->x, draws.pickPixel->y}, {1, 1}};
    }
    vkCmdSetScissor(commandBuffer_, 0, 1, &rendering.renderArea);
    vkCmdBeginRendering(commandBuffer_, &rendering);
    recordGeometry(draws.opaque, PipelineType::Picking);
    recordGeometry(draws.transmissive, PipelineType::Picking);
    recordGeometry(draws.blended, PipelineType::Picking);
    vkCmdEndRendering(commandBuffer_);
}

void Renderer::recordPickCopy(VkImage ids, VkOffset2D pixel)
{
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageOffset = {pixel.x, pixel.y, 0};
    copy.imageExtent = {1, 1, 1};
    vkCmdCopyImageToBuffer(commandBuffer_, ids, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           pickReadback_.handle, 1, &copy);

    VkBufferMemoryBarrier2 buffer{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
    buffer.buffer = pickReadback_.handle;
    buffer.size = sizeof(uint32_t);
    buffer.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    buffer.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    buffer.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    buffer.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    buffer.srcQueueFamilyIndex = buffer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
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

void Renderer::recordFullscreen(VkPipeline pipeline, VkPipelineLayout layout, VkDescriptorSet input,
                                VkImageView target, VkExtent2D extent, const glm::vec4* parameters)
{
    const VkViewport viewport{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, extent};
    vkCmdSetViewport(commandBuffer_, 0, 1, &viewport);
    vkCmdSetScissor(commandBuffer_, 0, 1, &scissor);
    vkCmdBindPipeline(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    color.imageView = target;
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea.extent = extent;
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &color;
    vkCmdBeginRendering(commandBuffer_, &rendering);
    vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &input,
                            0, nullptr);
    if (parameters)
        vkCmdPushConstants(commandBuffer_, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(glm::vec4), parameters);
    vkCmdDraw(commandBuffer_, 3, 1, 0, 0);
    vkCmdEndRendering(commandBuffer_);
}

void Renderer::recordTransmissionBackground(VkImage hdr)
{
    const uint32_t mipLevels = std::bit_width(std::max(sceneExtent_.width, sceneExtent_.height));
    if (!transmissionBackground_.handle)
    {
        transmissionBackground_ =
            context_.createImage(sceneExtent_, hdrFormat,
                                 VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                     VK_IMAGE_USAGE_SAMPLED_BIT,
                                 VK_IMAGE_ASPECT_COLOR_BIT, mipLevels);
        writeSampledImage(transmissionSets_[1], 0, transmissionBackground_.view, linearMipSampler_);
    }

    VkImageMemoryBarrier2 source{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    source.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    source.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    source.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    source.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    source.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    source.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    source.srcQueueFamilyIndex = source.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    source.image = hdr;
    source.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    auto target = source;
    target.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    target.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    target.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    target.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    target.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    target.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    target.image = transmissionBackground_.handle;
    const std::array copyBarriers{source, target};
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.imageMemoryBarrierCount = static_cast<uint32_t>(copyBarriers.size());
    dependency.pImageMemoryBarriers = copyBarriers.data();
    vkCmdPipelineBarrier2(commandBuffer_, &dependency);
    const VkImageSubresourceLayers layer{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    const VkImageCopy copy{layer, {}, layer, {}, {sceneExtent_.width, sceneExtent_.height, 1}};
    vkCmdCopyImage(commandBuffer_, hdr, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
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

void Renderer::recordForward(const RenderQueue& draws, const VulkanImage& hdr,
                             VkImageView depthView, VkImageView msaaView)
{
    const bool hasTransmission = draws.needsTransmissionBackground;
    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    color.imageView = msaaView ? msaaView : hdr.view;
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.clearValue.color = {{0.0f, 0.0f, 0.0f, 1.0f}};
    if (sceneSamples_ != VK_SAMPLE_COUNT_1_BIT)
    {
        color.storeOp =
            hasTransmission ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
        color.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
        color.resolveImageView = hdr.view;
        color.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }
    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageView = depthView;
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
    const std::array screenSets{transmissionSets_[0], screenSet_};
    vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout_, 2, 2,
                            screenSets.data(), 0, nullptr);
    recordGeometry(draws.opaque, PipelineType::Mesh);
    if (hasTransmission)
    {
        vkCmdEndRendering(commandBuffer_);
        recordTransmissionBackground(hdr.handle);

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
}

void Renderer::recordPostprocess(uint32_t imageIndex, VkRect2D region,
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
        overlay(commandBuffer_);
    vkCmdEndRendering(commandBuffer_);
}

void Renderer::recordFrame(uint32_t imageIndex, const RenderQueue& draws, VkRect2D region,
                           bool bloom, bool meterExposure, const GpuScene& scene,
                           const ShadowUpdates& shadows,
                           const std::function<void(VkCommandBuffer)>& overlay)
{
    checkVk(vkResetCommandBuffer(commandBuffer_, 0), "Reset command buffer");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    checkVk(vkBeginCommandBuffer(commandBuffer_, &begin), "Begin command buffer");

    using Usage = FrameGraph::Usage;
    FrameGraph graph(texturePool_);

    // Only dirty layers need transitions. All cached layers stay in shadow-sampling layout.
    std::vector<FrameGraph::Texture> shadowLayers;
    const auto addShadows = [&](const char* name, const std::vector<ShadowPass>& layers)
    {
        if (layers.empty())
            return;
        auto& pass = graph.addPass(name,
                                   [this, &layers]
                                   {
                                       for (const auto& layer : layers)
                                           recordDepth(layer.draws, layer.type, layer.layer);
                                   });
        for (const auto& layer : layers)
        {
            const auto& image = layer.type == DepthPass::Directional ? shadowMap_
                                : layer.type == DepthPass::Point     ? pointShadowMap_
                                                                     : spotShadowMap_;
            auto texture = graph.importTexture(name, image, Usage::ShadowSample, layer.layer);
            pass.write(texture, Usage::DepthAttachment);
            shadowLayers.push_back(texture);
        }
    };
    addShadows("Directional shadows", shadows.sun);
    addShadows(shadows.localIsSpot ? "Spot shadows" : "Point shadows", shadows.local);

    // Buffer dependencies are synchronized inside the pass. The graph tracks images.
    if (culling_.count)
        graph
            .addPass("Culling",
                     [&]
                     {
                         recordCulling(scene.viewProjection);
                     })
            .sideEffect();

    constexpr auto sampledColor = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    constexpr auto depthUsage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    const auto addFilter = [&](const char* name, const ScreenFilter& filter,
                               FrameGraph::Texture input, VkFormat format, VkSampler sampler,
                               glm::vec4 parameters)
    {
        // Raw, horizontal, vertical. The graph can reuse the raw image for the final output.
        const std::array steps{parameters, glm::vec4(1.0f / halfExtent_.width, 0, 0, 0),
                               glm::vec4(0, 1.0f / halfExtent_.height, 0, 0)};
        for (size_t i = 0; i < steps.size(); ++i)
        {
            const auto output = graph.createTexture(name, {halfExtent_, format, sampledColor});
            const auto set = filter.sets[i];
            graph
                .addPass(name,
                         [&, input, output, set, sampler, step = steps[i]]
                         {
                             writeSampledImage(set, 0, graph.image(input).view, sampler);
                             recordFullscreen(filter.pipeline, filterPipelineLayout_, set,
                                              graph.image(output).view, halfExtent_, &step);
                         })
                .read(input)
                .write(output);
            input = output;
            sampler = clampSampler_;
        }
        return input;
    };

    const bool ssao = scene.renderOptions.w != 0;
    const bool ssr = scene.ssrParams.z > 0.0f;
    FrameGraph::Texture cameraDepth, ao, surface, reflection;
    if (ssao || ssr)
    {
        cameraDepth = graph.createTexture("Camera depth", {halfExtent_, depthFormat_,
                                                           depthUsage | VK_IMAGE_USAGE_SAMPLED_BIT,
                                                           VK_IMAGE_ASPECT_DEPTH_BIT});
        auto& pass = graph.addPass(
            "Depth",
            [&]
            {
                recordDepth(draws.opaque, DepthPass::Camera, 0, graph.image(cameraDepth).view,
                            ssr ? graph.image(surface).view : VK_NULL_HANDLE);
            });
        pass.write(cameraDepth, Usage::DepthAttachment);
        if (ssr)
        {
            surface =
                graph.createTexture("Normal + roughness", {halfExtent_, hdrFormat, sampledColor});
            pass.write(surface);
        }
    }
    if (ssao)
        ao =
            addFilter("SSAO", ssao_, cameraDepth, aoFormat, shadowSampler_, scene.cameraProjection);
    if (ssr)
    {
        constexpr uint32_t tile = HIZ_TILE_SIZE;
        const VkExtent2D size{(halfExtent_.width + tile - 1) / tile,
                              (halfExtent_.height + tile - 1) / tile};
        const auto hiZ = graph.createTexture("Hi-Z", {size, hiZFormat, sampledColor});
        graph
            .addPass("Hi-Z",
                     [&, size, hiZ]
                     {
                         writeSampledImage(hiZSet_, 0, graph.image(cameraDepth).view,
                                           shadowSampler_);
                         recordFullscreen(hiZPipeline_, filterPipelineLayout_, hiZSet_,
                                          graph.image(hiZ).view, size);
                     })
            .read(cameraDepth)
            .write(hiZ);

        const auto history =
            graph.importTexture("Previous HDR", reflections_.previous.image, Usage::FragmentSample);
        // The graph tracks mip 0. The blits transition the rest of the chain for SSR.
        if (reflections_.mipLevels > 1)
            graph
                .addPass("Mipmaps",
                         [&, history]
                         {
                             context_.blitMipmaps(graph.image(history), sceneExtent_, 0,
                                                  reflections_.mipLevels, commandBuffer_);
                         })
                .read(history, Usage::TransferSource)
                .sideEffect();

        reflection = graph.createTexture("Reflections", {halfExtent_, hdrFormat, sampledColor});
        graph
            .addPass(
                "SSR",
                [&, hiZ, history]
                {
                    writeSampledImage(ssrSet_, 0, graph.image(cameraDepth).view, shadowSampler_);
                    writeSampledImage(ssrSet_, 2, graph.image(surface).view, clampSampler_);
                    writeSampledImage(ssrSet_, 3, graph.image(hiZ).view, shadowSampler_);
                    writeSampledImage(ssrSet_, 4, graph.image(history).view, linearMipSampler_);
                    recordFullscreen(ssrPipeline_, ssrPipelineLayout_, ssrSet_,
                                     graph.image(reflection).view, halfExtent_);
                })
            .read(cameraDepth)
            .read(surface)
            .read(hiZ)
            .read(history)
            .write(reflection);
    }

    // MSAA resolve, transmission mip generation and resuming with LOAD stay inside Forward.
    constexpr auto readableColor = sampledColor | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    auto current = reflections_.current.image;
    current.view = reflections_.current.attachment;
    const auto hdr = current.handle
                         ? graph.importTexture("HDR", current, Usage::Discard)
                         : graph.createTexture("HDR", {sceneExtent_, hdrFormat, readableColor});
    const auto depth =
        graph.createTexture("Scene depth", {sceneExtent_, depthFormat_, depthUsage,
                                            VK_IMAGE_ASPECT_DEPTH_BIT, sceneSamples_});
    const bool multisampled = sceneSamples_ != VK_SAMPLE_COUNT_1_BIT;
    FrameGraph::Texture msaa;
    if (multisampled)
        msaa = graph.createTexture("MSAA color", {sceneExtent_, hdrFormat, msaaColorUsage,
                                                  VK_IMAGE_ASPECT_COLOR_BIT, sceneSamples_});
    auto& forward =
        graph.addPass("Forward",
                      [&]
                      {
                          recordForward(draws, graph.image(hdr), graph.image(depth).view,
                                        multisampled ? graph.image(msaa).view : VK_NULL_HANDLE);
                      });
    for (auto layer : shadowLayers)
        forward.read(layer, Usage::ShadowSample);
    if (ssao)
        forward.read(ao);
    if (ssr)
        forward.read(cameraDepth).read(surface).read(reflection);
    forward.write(hdr).write(depth, Usage::DepthAttachment);
    if (multisampled)
        forward.write(msaa);

    // The postprocess shader still needs a valid integer descriptor without a selection.
    const auto idSize = draws.needsPicking() ? sceneExtent_ : VkExtent2D{1, 1};
    const auto ids = graph.createTexture("Object IDs", {idSize, objectIdFormat, readableColor});
    if (draws.needsPicking())
    {
        const auto pickDepth = graph.createTexture(
            "Picking depth", {sceneExtent_, depthFormat_, depthUsage, VK_IMAGE_ASPECT_DEPTH_BIT});
        graph
            .addPass("Picking",
                     [&, pickDepth]
                     {
                         recordPicking(draws, graph.image(ids).view, graph.image(pickDepth).view);
                     })
            .write(ids)
            .write(pickDepth, Usage::DepthAttachment);
    }

    if (meterExposure)
        graph
            .addPass("Metering",
                     [&]
                     {
                         recordExposureMeter();
                     })
            .read(hdr, Usage::ComputeSample)
            .sideEffect();

    FrameGraph::Texture glow;
    if (bloom)
        glow = addFilter("Bloom", bloom_, hdr, hdrFormat, clampSampler_,
                         {0, 0, settings.bloomThreshold, 1});

    const auto output = graph.importTexture("Swapchain", {images_[imageIndex]}, Usage::Discard);
    auto& post = graph.addPass("Post-process",
                               [&]
                               {
                                   recordPostprocess(imageIndex, region, overlay);
                               });
    post.read(hdr).write(output);
    // Without an outline only the descriptor layout matters. Clicks use the readback pass.
    post.read(ids, draws.selectedId ? Usage::FragmentSample : Usage::DescriptorOnly);
    if (bloom)
        post.read(glow);

    if (draws.pickPixel)
        graph
            .addPass("Readback",
                     [&]
                     {
                         recordPickCopy(graph.image(ids).handle,
                                        {draws.pickPixel->x, draws.pickPixel->y});
                     })
            .read(ids, Usage::TransferSource)
            .sideEffect();

    graph.present(output);
    graph.compile();
    profiler_.current.textures = texturePool_.stats();

    // Metering and postprocessing share a set. Resolve all its views before either binds it.
    writeSampledImage(postprocessSet_, 0, graph.image(hdr).view, clampSampler_);
    writeSampledImage(postprocessSet_, 2, graph.image(bloom ? glow : hdr).view, clampSampler_);
    writeSampledImage(postprocessSet_, 3, graph.image(ids).view, VK_NULL_HANDLE);
    // Vulkan requires valid bindings even when the corresponding effect is disabled.
    const auto fallback = brdfLut_.view;
    writeSampledImage(screenSet_, 0, ssao ? graph.image(ao).view : fallback, clampSampler_);
    writeSampledImage(screenSet_, 1, ssr ? graph.image(cameraDepth).view : fallback,
                      shadowSampler_);
    writeSampledImage(screenSet_, 2, ssr ? graph.image(surface).view : fallback, clampSampler_);
    writeSampledImage(screenSet_, 3, ssr ? graph.image(reflection).view : fallback, clampSampler_);

    graph.execute(commandBuffer_, profiler_);
    checkVk(vkEndCommandBuffer(commandBuffer_), "End command buffer");
}
