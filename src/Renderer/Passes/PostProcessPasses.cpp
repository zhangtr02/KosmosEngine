#include "Renderer/PostProcess/ColorGrading.h"
#include "Renderer/Renderer.h"
#include "Renderer/ShaderTypes.h"
#include <GLFW/glfw3.h>
#include <cstring>
namespace
{
constexpr uint32_t meteringGroups = 512;
constexpr size_t exposureReadbackBytes = meteringGroups * sizeof(glm::vec2);
} // namespace

void Renderer::updateColorLut(const WhiteBalance& balance)
{
    if (colorLut_.handle && lutWhiteBalance_ == balance)
        return;

    constexpr auto size = ColorGrading::lutSize;
    const auto lut = ColorGrading::makeLut(balance);
    auto image =
        context_.uploadImage(lut.data(), {size, size}, hdrFormat, lut.size() * sizeof(uint64_t), 1,
                             commandBuffer_, frameFence_, {}, size);
    writeSampledImage(postprocessSet_, 4, image.view, clampSampler_);
    context_.destroyImage(colorLut_);
    colorLut_ = image;
    lutWhiteBalance_ = balance;
}

void Renderer::createExposureMeter()
{
    meteringPipeline_ = context_.createComputePipeline(pipelines_.postprocessPipelineLayout,
                                                       "exposure_metering.compute.spv");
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
                            pipelines_.postprocessPipelineLayout, 0, 1, &postprocessSet_, 0,
                            nullptr);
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
    color.imageView = swapchain_.views[imageIndex];
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.clearValue.color = {{0.0f, 0.0f, 0.0f, 1.0f}};
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &color;
    rendering.renderArea.extent = swapchain_.extent;
    vkCmdBeginRendering(commandBuffer_, &rendering);
    vkCmdBindPipeline(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      pipelines_.postprocessPipeline);
    vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            pipelines_.postprocessPipelineLayout, 0, 1, &postprocessSet_, 0,
                            nullptr);
    vkCmdDraw(commandBuffer_, 3, 1, 0, 0);
    if (overlay)
        overlay(commandBuffer_);
    vkCmdEndRendering(commandBuffer_);
}
