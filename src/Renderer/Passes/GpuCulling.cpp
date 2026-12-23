#include "Renderer/Renderer.h"
#include "Renderer/ShaderTypes.h"

#include <algorithm>

namespace
{
struct CullParams
{
    glm::mat4 viewProjection;
    uint32_t count;
};

// Small batches keep the fixed-count path to avoid extra count reads.
constexpr uint32_t minBatchSize = 64;
struct CompactBatch
{
    uint32_t first, count, output;
};
static_assert(sizeof(CompactBatch) == 12);
} // namespace

void Renderer::prepareCulling(RenderQueue& draws, bool hasDepth)
{
    auto& gpu = culling_;
    gpu.count = draws.commandCount;
    gpu.batchCount = 0;

    // Direct and indirect draws share a vertex shader, so binding 5 must always be valid.
    auto* inputs = static_cast<GpuDraw*>(mapStorageBuffer(
        gpu.inputs, gpu.inputBytes, std::max(1u, gpu.count) * sizeof(GpuDraw), 5, gpu.count != 0));
    if (!inputs)
        return;

    // Prefix of the buffer holds the original commands. Append disjoint output
    // ranges so different Forward and Depth boundaries cannot overwrite each other.
    uint32_t slots = gpu.count;
    std::vector<CompactBatch> batches;
    const auto compact = [&](uint32_t first, uint32_t count) -> uint32_t
    {
        if (count < minBatchSize || count > context_.maxIndirectDraws ||
            batches.size() >= context_.maxCompactBatches)
            return 0;
        const auto output = slots;
        slots += 1 + count; // Count stored in the first word of the header slot.
        batches.push_back({first, count, output});
        return output;
    };

    // All camera passes share the same visibility result, including Picking.
    const bool needsDepthBatch = hasDepth || draws.needsPicking();
    const uint32_t passes = 1u + hasDepth + draws.needsPicking();
    for (auto& item : draws.opaque)
    {
        const auto& draw = *item.renderable;
        if (draw.path == DrawPath::Direct)
            continue;
        item.forwardCompact = compact(item.firstCommand, item.forwardCount);
        if (needsDepthBatch)
            item.depthCompact = item.depthCount == item.forwardCount
                                    ? item.forwardCompact
                                    : compact(item.firstCommand, item.depthCount);
        const auto& primitive = *draw.primitive;
        inputs[item.firstCommand] = {draw.transform,
                                     draw.bounds->center(),
                                     primitive.indexCount,
                                     draw.bounds->extent(),
                                     primitive.firstIndex,
                                     primitive.vertexOffset,
                                     passes,
                                     primitive.materialIndex,
                                     draw.instance->objectId};
    }
    vkUnmapMemory(context_.device, gpu.inputs.memory);
    gpu.batchCount = static_cast<uint32_t>(batches.size());
    if (gpu.batchCount)
    {
        auto* mapped = static_cast<CompactBatch*>(mapStorageBuffer(
            gpu.batches, gpu.batchBytes, batches.size() * sizeof(CompactBatch), 8, true));
        std::ranges::copy(batches, mapped);
        vkUnmapMemory(context_.device, gpu.batches.memory);
    }
    ensureStorageBuffer(gpu.commands, gpu.commandBytes,
                        slots * sizeof(VkDrawIndexedIndirectCommand), 6,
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
        layout.pSetLayouts = &pipelines_.frameLayout;
        layout.pushConstantRangeCount = 1;
        layout.pPushConstantRanges = &push;
        checkVk(vkCreatePipelineLayout(context_.device, &layout, nullptr, &gpu.layout),
                "Create culling pipeline layout");
        gpu.pipeline = context_.createComputePipeline(gpu.layout, "culling.compute.spv");
    }
    if (gpu.batchCount && !gpu.compactPipeline)
        gpu.compactPipeline = context_.createComputePipeline(gpu.layout, "compact.compute.spv");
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
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &barrier;
    if (gpu.batchCount)
    {
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        barrier.dstAccessMask =
            VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        vkCmdPipelineBarrier2(commandBuffer_, &dependency);
        vkCmdBindPipeline(commandBuffer_, VK_PIPELINE_BIND_POINT_COMPUTE, gpu.compactPipeline);
        vkCmdDispatch(commandBuffer_, gpu.batchCount, 1, 1);
    }
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_HOST_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_HOST_READ_BIT;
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
