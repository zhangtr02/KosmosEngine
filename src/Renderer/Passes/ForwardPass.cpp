#include "Renderer/RenderPipeline.h"
#include "Renderer/ShaderTypes.h"
#include <algorithm>
#include <bit>

void RenderPipeline::recordTransmissionBackground(VkImage hdr)
{
    const uint32_t mipLevels = std::bit_width(std::max(sceneExtent_.width, sceneExtent_.height));
    if (!transmissionBackground_.handle)
    {
        transmissionBackground_ =
            context_.createImage(sceneExtent_, hdrFormat,
                                 VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                     VK_IMAGE_USAGE_SAMPLED_BIT,
                                 VK_IMAGE_ASPECT_COLOR_BIT, mipLevels);
    }
    writeSampledImage(descriptors().transmission[1], 0, transmissionBackground_.view,
                      linearMipSampler_);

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
    vkCmdPipelineBarrier2(frame().command, &dependency);
    const VkImageSubresourceLayers layer{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    const VkImageCopy copy{layer, {}, layer, {}, {sceneExtent_.width, sceneExtent_.height, 1}};
    vkCmdCopyImage(frame().command, hdr, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   transmissionBackground_.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    context_.generateMipmaps(transmissionBackground_, sceneExtent_, 1, mipLevels, frame().command);

    source.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    source.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    source.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    source.dstAccessMask =
        VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    std::swap(source.oldLayout, source.newLayout);
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &source;
    vkCmdPipelineBarrier2(frame().command, &dependency);
}

void RenderPipeline::recordForward(const RenderQueue& draws, const GpuScene& scene,
                                   const VulkanImage& hdr, VkImageView depthView,
                                   VkImageView msaaView)
{
    const bool debug = isSurfaceView(scene.debugView);
    const auto depthStore =
        scene.taaEnabled ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
    const bool hasTransmission = !debug && draws.needsTransmissionBackground;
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
    depth.storeOp = hasTransmission ? VK_ATTACHMENT_STORE_OP_STORE : depthStore;
    depth.clearValue.depthStencil = {0.0f, 0};
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea.extent = sceneExtent_;
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &color;
    rendering.pDepthAttachment = &depth;
    vkCmdBeginRendering(frame().command, &rendering);
    const VkViewport viewport{
        0.0f, 0.0f, static_cast<float>(sceneExtent_.width), static_cast<float>(sceneExtent_.height),
        0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, sceneExtent_};
    vkCmdSetViewport(frame().command, 0, 1, &viewport);
    vkCmdSetScissor(frame().command, 0, 1, &scissor);
    // Bind valid fallback textures even when a shader branch skips sampling.
    const std::array screenSets{descriptors().transmission[0], descriptors().screen};
    vkCmdBindDescriptorSets(frame().command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            pipelines_.geometryLayout, 2, 2, screenSets.data(), 0, nullptr);
    const auto mesh = debug ? PipelineType::DebugMesh : PipelineType::Mesh;
    geometry_.record(draws.opaque, mesh);
    if (hasTransmission)
    {
        vkCmdEndRendering(frame().command);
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
        vkCmdPipelineBarrier2(frame().command, &resumeRendering);
        color.loadOp = depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        if (sceneSamples_ != VK_SAMPLE_COUNT_1_BIT)
            color.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depth.storeOp = depthStore;
        vkCmdBeginRendering(frame().command, &rendering);
        vkCmdBindDescriptorSets(frame().command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                pipelines_.geometryLayout, 2, 1, &descriptors().transmission[1], 0,
                                nullptr);
    }
    geometry_.record(draws.transmissive, mesh);
    geometry_.record(draws.blended,
                     debug ? PipelineType::DebugTransparent : PipelineType::Transparent);
    vkCmdEndRendering(frame().command);
}
