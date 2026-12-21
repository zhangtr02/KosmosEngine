#include "Renderer.h"
#include "ShaderTypes.h"

#include <algorithm>

namespace
{
struct CullParams
{
    glm::mat4 viewProjection;
    uint32_t count;
};
} // namespace

void Renderer::prepareCulling(const RenderQueue& draws, bool hasDepth)
{
    auto& gpu = culling_;
    gpu.count = draws.commandCount;

    // Direct and indirect draws share a vertex shader, so binding 5 must always be valid.
    auto* inputs = static_cast<GpuDraw*>(mapStorageBuffer(
        gpu.inputs, gpu.inputBytes, std::max(1u, gpu.count) * sizeof(GpuDraw), 5, gpu.count != 0));
    if (!inputs)
        return;

    // Depth and Forward consume this same compact sequence of candidates in queue order.
    for (const auto& item : draws.opaque)
    {
        const auto& draw = *item.renderable;
        const uint32_t passes =
            uint32_t(item.forwardCount() != 0) + uint32_t(hasDepth && item.depthCount);
        if (!passes)
            continue;
        const auto& part = *draw.part;
        inputs[item.firstCommand] = {draw.transform,
                                     draw.bounds->center(),
                                     part.indexCount,
                                     draw.bounds->extent(),
                                     part.firstIndex,
                                     part.vertexOffset,
                                     passes,
                                     part.materialIndex,
                                     uint32_t(item.sharedCount != 0)};
    }
    vkUnmapMemory(context_.device, gpu.inputs.memory);
    ensureStorageBuffer(gpu.commands, gpu.commandBytes,
                        gpu.count * sizeof(VkDrawIndexedIndirectCommand), 6,
                        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
    const uint32_t groups = (gpu.count + 63) / 64;
    auto* stats = static_cast<const glm::uvec2*>(
        mapStorageBuffer(gpu.stats, gpu.statsBytes, groups * sizeof(glm::uvec2), 7, true));
    gpu.groups = {stats, groups};
    if (!gpu.pipeline)
    {
        const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(CullParams)};
        VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layout.setLayoutCount = 1;
        layout.pSetLayouts = &frameLayout_;
        layout.pushConstantRangeCount = 1;
        layout.pPushConstantRanges = &push;
        checkVk(vkCreatePipelineLayout(context_.device, &layout, nullptr, &gpu.layout),
                "Create culling pipeline layout");
        gpu.pipeline = context_.createComputePipeline(gpu.layout, "culling.compute.spv");
    }
}

void Renderer::recordCulling(const glm::mat4& viewProjection)
{
    const auto& gpu = culling_;
    const CullParams params{viewProjection, gpu.count};
    vkCmdBindPipeline(commandBuffer_, VK_PIPELINE_BIND_POINT_COMPUTE, gpu.pipeline);
    vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_COMPUTE, gpu.layout, 0, 1,
                            &frameSet_, 0, nullptr);
    vkCmdPushConstants(commandBuffer_, gpu.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(params),
                       &params);
    vkCmdDispatch(commandBuffer_, static_cast<uint32_t>(gpu.groups.size()), 1, 1);

    VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_HOST_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_HOST_READ_BIT;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(commandBuffer_, &dependency);
}

void Renderer::collectCulling()
{
    // Only the profiler reads the results, after the existing frame fence.
    auto& gpu = culling_;
    if (gpu.groups.empty())
        return;
    auto& profile = profiler_.current;
    for (const auto& group : gpu.groups)
    {
        profile.visible -= group.x;
        profile.culled += group.x;
        profile.triangles += group.y;
    }
    vkUnmapMemory(context_.device, gpu.stats.memory);
    gpu.groups = {};
    gpu.count = 0;
}
