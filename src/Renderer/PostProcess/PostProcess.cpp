#include "Core/Time.h"
#include "Renderer/PostProcess/ColorGrading.h"
#include "Renderer/RenderPipeline.h"
#include "Renderer/ShaderTypes.h"
#include <cstring>
#include <utility>

namespace
{
constexpr uint32_t meteringGroups = 512;
constexpr size_t exposureReadbackBytes = meteringGroups * sizeof(glm::vec2);
} // namespace

void RenderPipeline::updateColorLut(const WhiteBalance& balance)
{
    if (colorLut_.handle && lutWhiteBalance_ == balance)
        return;

    constexpr auto size = ColorGrading::lutSize;
    const auto lut = ColorGrading::makeLut(balance, jobs_);
    auto image =
        context_.uploadImage(lut.data(), {size, size}, hdrFormat, lut.size() * sizeof(uint64_t), 1,
                             frame().command, frame().fence, {}, size);
    // The synchronous upload used the graphics queue, so older draws have finished.
    for (auto& slot : frames_.slots())
        writeSampledImage(slot.resources.descriptors.postprocess, 4, image.view, clampSampler_);
    context_.destroyImage(colorLut_);
    colorLut_ = image;
    lutWhiteBalance_ = balance;
}

void RenderPipeline::createExposureMeter()
{
    if (!meteringPipeline_)
        meteringPipeline_ = context_.createComputePipeline(pipelines_.postprocessPipelineLayout,
                                                           "exposure_metering.compute.spv");
    frame().resources.exposureReadback = context_.allocator.createBuffer(
        exposureReadbackBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, BufferMemory::Readback);
    const VkDescriptorBufferInfo buffer{frame().resources.exposureReadback.handle, 0,
                                        exposureReadbackBytes};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = descriptors().postprocess;
    write.dstBinding = 5;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    write.pBufferInfo = &buffer;
    vkUpdateDescriptorSets(context_.device, 1, &write, 0, nullptr);
}

void RenderPipeline::updateExposure(bool enabled)
{
    if (!enabled)
    {
        for (auto& slot : frames_.slots())
            slot.metered = false;
        history_.exposure.reset();
        return;
    }
    if (!std::exchange(frame().metered, false))
        return;

    // The frame fence has completed. Finish the reduction without another GPU wait.
    std::array<glm::vec2, meteringGroups> partials;
    std::memcpy(partials.data(), frame().resources.exposureReadback.mapped, exposureReadbackBytes);
    glm::dvec2 total(0.0);
    for (const auto& partial : partials)
        total += glm::dvec2(partial);
    if (total.y > 0.0)
        history_.exposure.meter(static_cast<float>(total.x / total.y), monotonicSeconds());
}

void RenderPipeline::recordExposureMeter()
{
    vkCmdBindPipeline(frame().command, VK_PIPELINE_BIND_POINT_COMPUTE, meteringPipeline_);
    vkCmdBindDescriptorSets(frame().command, VK_PIPELINE_BIND_POINT_COMPUTE,
                            pipelines_.postprocessPipelineLayout, 0, 1, &descriptors().postprocess,
                            0, nullptr);
    vkCmdDispatch(frame().command, meteringGroups, 1, 1);

    VkBufferMemoryBarrier2 readback{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
    readback.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    readback.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    readback.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    readback.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    readback.srcQueueFamilyIndex = readback.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    readback.buffer = frame().resources.exposureReadback.handle;
    readback.size = exposureReadbackBytes;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.bufferMemoryBarrierCount = 1;
    dependency.pBufferMemoryBarriers = &readback;
    vkCmdPipelineBarrier2(frame().command, &dependency);
}

void RenderPipeline::recordFullscreen(VkPipeline pipeline, VkPipelineLayout layout,
                                      VkDescriptorSet input, VkImageView target, VkExtent2D extent,
                                      const glm::vec4* parameters)
{
    const VkViewport viewport{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, extent};
    vkCmdSetViewport(frame().command, 0, 1, &viewport);
    vkCmdSetScissor(frame().command, 0, 1, &scissor);
    vkCmdBindPipeline(frame().command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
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
    vkCmdBeginRendering(frame().command, &rendering);
    vkCmdBindDescriptorSets(frame().command, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &input,
                            0, nullptr);
    if (parameters)
        vkCmdPushConstants(frame().command, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(glm::vec4), parameters);
    vkCmdDraw(frame().command, 3, 1, 0, 0);
    vkCmdEndRendering(frame().command);
}

void RenderPipeline::recordPostprocess(uint32_t imageIndex, VkRect2D region,
                                       const std::function<void(VkCommandBuffer)>& overlay)
{
    const VkViewport output{float(region.offset.x),
                            float(region.offset.y),
                            float(region.extent.width),
                            float(region.extent.height),
                            0.0f,
                            1.0f};
    vkCmdSetViewport(frame().command, 0, 1, &output);
    vkCmdSetScissor(frame().command, 0, 1, &region);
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
    vkCmdBeginRendering(frame().command, &rendering);
    vkCmdBindPipeline(frame().command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      pipelines_.postprocessPipeline);
    vkCmdBindDescriptorSets(frame().command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            pipelines_.postprocessPipelineLayout, 0, 1, &descriptors().postprocess,
                            0, nullptr);
    vkCmdDraw(frame().command, 3, 1, 0, 0);
    if (overlay)
        overlay(frame().command);
    vkCmdEndRendering(frame().command);
}

// FrameGraph records callbacks after setup returns. Capture texture handles and steps by value.
FrameGraph::Texture RenderPipeline::addFilter(FrameGraph& graph, const char* name,
                                              VkPipeline pipeline,
                                              const std::array<VkDescriptorSet, 3>& sets,
                                              FrameGraph::Texture input, VkFormat format,
                                              VkSampler sampler, glm::vec4 parameters)
{
    constexpr auto sampledColor = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    // Raw, horizontal, vertical. The graph can reuse the raw image for the final output.
    const std::array steps{parameters, glm::vec4(1.0f / halfExtent_.width, 0, 0, 0),
                           glm::vec4(0, 1.0f / halfExtent_.height, 0, 0)};
    for (size_t i = 0; i < steps.size(); ++i)
    {
        const auto output = graph.createTexture(name, {halfExtent_, format, sampledColor});
        const auto set = sets[i];
        graph
            .addPass(name,
                     [this, &graph, input, output, set, sampler, step = steps[i], pipeline]
                     {
                         writeSampledImage(set, 0, graph.image(input).view, sampler);
                         recordFullscreen(pipeline, pipelines_.filterPipelineLayout, set,
                                          graph.image(output).view, halfExtent_, &step);
                     })
            .read(input)
            .write(output);
        input = output;
        sampler = clampSampler_;
    }
    return input;
}
