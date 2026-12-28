#include "GpuCulling.h"
#include "Renderer/Frame/FrameResources.h"
#include "Renderer/Profiling/FrameProfiler.h"
#include "Renderer/Scene/RenderQueue.h"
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

void GpuCulling::prepare(VulkanContext& context, FrameResources& resources,
                         VkDescriptorSetLayout frameLayout, RenderQueue& draws, bool hasDepth)
{
    count_ = draws.commandCount;
    batchCount_ = 0;

    // Direct and indirect draws share a vertex shader, so binding 5 must always be valid.
    auto* inputs = static_cast<GpuDraw*>(resources.mappedData(
        FrameBinding::Draws, std::max(1u, count_) * sizeof(GpuDraw), count_ != 0));
    if (!inputs)
        return;

    // Prefix of the buffer holds the original commands. Append disjoint output
    // ranges so different Forward and Depth boundaries cannot overwrite each other.
    uint32_t slots = count_;
    std::vector<CompactBatch> batches;
    const auto compact = [&](uint32_t first, uint32_t count) -> uint32_t
    {
        if (count < minBatchSize || count > context.maxIndirectDraws ||
            batches.size() >= context.maxCompactBatches)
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
    batchCount_ = static_cast<uint32_t>(batches.size());
    if (batchCount_)
    {
        auto* mapped = static_cast<CompactBatch*>(
            resources.mappedData(FrameBinding::Batches, batches.size() * sizeof(CompactBatch)));
        std::ranges::copy(batches, mapped);
    }
    resources.ensureCommands(slots * sizeof(VkDrawIndexedIndirectCommand));
    const uint32_t groups = (count_ + 63) / 64;
    auto* stats = static_cast<const glm::uvec2*>(
        resources.mappedData(FrameBinding::Stats, groups * sizeof(glm::uvec2)));
    resources.cullingStats = {stats, groups};
    if (!pipeline_)
    {
        const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(CullParams)};
        VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layout.setLayoutCount = 1;
        layout.pSetLayouts = &frameLayout;
        layout.pushConstantRangeCount = 1;
        layout.pPushConstantRanges = &push;
        checkVk(vkCreatePipelineLayout(context.device, &layout, nullptr, &layout_),
                "Create culling pipeline layout");
        pipeline_ = context.createComputePipeline(layout_, "culling.compute.spv");
    }
    if (batchCount_ && !compactPipeline_)
        compactPipeline_ = context.createComputePipeline(layout_, "compact.compute.spv");
}

void GpuCulling::record(VkCommandBuffer command, VkDescriptorSet frameSet,
                        const glm::mat4& viewProjection) const
{
    const CullParams params{viewProjection, count_};
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &frameSet, 0,
                            nullptr);
    vkCmdPushConstants(command, layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(params), &params);
    vkCmdDispatch(command, (count_ + 63) / 64, 1, 1);

    VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &barrier;
    if (batchCount_)
    {
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        barrier.dstAccessMask =
            VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        vkCmdPipelineBarrier2(command, &dependency);
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, compactPipeline_);
        vkCmdDispatch(command, batchCount_, 1, 1);
    }
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_HOST_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_HOST_READ_BIT;
    vkCmdPipelineBarrier2(command, &dependency);
}

void GpuCulling::collect(FrameResources& resources, FrameProfile& profile)
{
    // Only the profiler reads the results, after the existing frame fence.
    if (resources.cullingStats.empty())
        return;
    for (const auto& group : resources.cullingStats)
    {
        profile.visible -= group.x;
        profile.culled += group.x;
        profile.triangles += group.y;
    }
    resources.cullingStats = {};
}

void GpuCulling::destroy(VkDevice device)
{
    vkDestroyPipeline(device, pipeline_, nullptr);
    vkDestroyPipeline(device, compactPipeline_, nullptr);
    vkDestroyPipelineLayout(device, layout_, nullptr);
}
