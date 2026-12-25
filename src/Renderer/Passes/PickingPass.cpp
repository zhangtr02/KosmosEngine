#include "PickingPass.h"
#include "GeometryPass.h"
#include "Renderer/Frame/FrameContext.h"
#include <cstring>
#include <utility>

void PickingPass::prepare(VulkanAllocator& allocator, const RenderQueue& draws)
{
    reset();
    if (draws.pickPixel && !readback_.handle)
        readback_ = allocator.createBuffer(sizeof(uint32_t), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                           BufferMemory::Readback);
}

void PickingPass::record(VkCommandBuffer command, const GeometryPass& geometry, VkExtent2D extent,
                         const RenderQueue& draws, VkImageView idsView, VkImageView depthView) const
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
    rendering.renderArea.extent = extent;
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &ids;
    rendering.pDepthAttachment = &depth;
    const VkViewport viewport{0, 0, float(extent.width), float(extent.height), 0, 1};
    vkCmdSetViewport(command, 0, 1, &viewport);
    // Without an outline only the clicked pixel needs rasterization.
    if (!draws.selectedId && draws.pickPixel)
    {
        rendering.renderArea = {{draws.pickPixel->x, draws.pickPixel->y}, {1, 1}};
    }
    vkCmdSetScissor(command, 0, 1, &rendering.renderArea);
    vkCmdBeginRendering(command, &rendering);
    geometry.record(draws.opaque, PipelineType::Picking);
    geometry.record(draws.transmissive, PipelineType::Picking);
    geometry.record(draws.blended, PipelineType::Picking);
    vkCmdEndRendering(command);
}

void PickingPass::readback(VkCommandBuffer command, VkImage ids, VkOffset2D pixel)
{
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageOffset = {pixel.x, pixel.y, 0};
    copy.imageExtent = {1, 1, 1};
    vkCmdCopyImageToBuffer(command, ids, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback_.handle, 1,
                           &copy);

    VkBufferMemoryBarrier2 buffer{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
    buffer.buffer = readback_.handle;
    buffer.size = sizeof(uint32_t);
    buffer.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    buffer.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    buffer.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    buffer.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    buffer.srcQueueFamilyIndex = buffer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.bufferMemoryBarrierCount = 1;
    dependency.pBufferMemoryBarriers = &buffer;
    vkCmdPipelineBarrier2(command, &dependency);
    pending_ = true;
}

std::optional<uint32_t> PickingPass::takeResult(const FrameContext& frame)
{
    if (!std::exchange(pending_, false))
        return {};
    // The editor consumes the result before mutating the next frame's scene.
    frame.wait();
    uint32_t id;
    std::memcpy(&id, readback_.mapped, sizeof(id));
    return id;
}
