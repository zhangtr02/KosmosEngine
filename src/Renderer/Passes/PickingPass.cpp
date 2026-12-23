#include "Renderer/Renderer.h"
#include <cstring>

void Renderer::preparePicking(const RenderQueue& draws)
{
    if (!pipelines_.pickingPipelines.front())
        createPipeline(PipelineType::Picking);
    if (draws.pickPixel && !pickReadback_.handle)
        pickReadback_ = context_.createBuffer(sizeof(uint32_t), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                              VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                  VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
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
