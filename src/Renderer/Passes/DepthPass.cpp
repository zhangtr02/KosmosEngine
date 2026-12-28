#include "Renderer/RenderPipeline.h"

void RenderPipeline::recordDepth(std::span<const DrawItem> draws, DepthPass type, uint32_t layer,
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
    vkCmdSetViewport(frame().command, 0, 1, &viewport);
    vkCmdSetScissor(frame().command, 0, 1, &scissor);
    vkCmdSetDepthCompareOp(frame().command, camera ? VK_COMPARE_OP_GREATER : VK_COMPARE_OP_LESS);
    depth.imageView = camera  ? cameraDepth
                      : spot  ? spotShadowMap_.view
                      : point ? pointShadowFaces_[layer]
                              : shadowLayers_[layer];
    const int depthView = camera  ? cameraDepthView
                          : spot  ? spotShadowView
                          : point ? int(layer)
                                  : -1 - int(layer);
    vkCmdBeginRendering(frame().command, &rendering);
    geometry_.record(draws, surface ? PipelineType::Surface : PipelineType::Depth, depthView,
                     sun ? pipelines_.opaqueSunDepth : VK_NULL_HANDLE);
    vkCmdEndRendering(frame().command);
}
