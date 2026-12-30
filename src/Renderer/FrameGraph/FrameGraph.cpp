#include "FrameGraph.h"
#include "Renderer/Profiling/FrameProfiler.h"

#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace
{
using Usage = FrameGraph::Usage;

bool isWrite(Usage usage)
{
    return usage == Usage::ColorAttachment || usage == Usage::DepthAttachment;
}

struct ImageState
{
    VkImageLayout layout;
    VkPipelineStageFlags2 stages;
    VkAccessFlags2 access;
};

ImageState imageState(Usage usage)
{
    switch (usage)
    {
    case Usage::Discard:
        return {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_NONE, 0};
    case Usage::ColorAttachment:
        return {VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT};
    case Usage::DepthReadOnly:
        return {VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                    VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT};
    case Usage::DepthAttachment:
        return {VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                    VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT};
    case Usage::DescriptorOnly:
    case Usage::FragmentSample:
    case Usage::ComputeSample:
        return {VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                usage == Usage::ComputeSample ? VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT
                                              : VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT};
    case Usage::ShadowSample:
        return {VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT};
    case Usage::TransferSource:
        return {VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                VK_ACCESS_2_TRANSFER_READ_BIT};
    case Usage::Present:
        return {VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_2_NONE, 0};
    }
    throw std::logic_error("Unknown image usage");
}
} // namespace

FrameGraph::Texture FrameGraph::createTexture(const char* name, const TextureDesc& desc)
{
    return addTexture({name, desc});
}

const VulkanImage& FrameGraph::image(Texture texture) const
{
    const auto& resource = resources_.at(texture.index);
    return resource.imported.handle ? resource.imported : pool_.image(resource.slot);
}

FrameGraph::Texture FrameGraph::importTexture(const char* name, VulkanImage image, Usage initial,
                                              uint32_t layer)
{
    if (!image.handle)
        throw std::logic_error(std::string("Missing image: ") + name);
    for (const auto& other : resources_)
        if (other.imported.handle == image.handle && other.layer == layer)
            throw std::logic_error(std::string("Duplicate image layer: ") + name);
    return addTexture({name, {}, image, layer, initial});
}

FrameGraph::Texture FrameGraph::addTexture(Resource resource)
{
    Texture texture{static_cast<uint32_t>(resources_.size())};
    resources_.push_back(resource);
    return texture;
}

FrameGraph::Pass& FrameGraph::addPass(const char* name, std::function<void()> record)
{
    auto& pass = passes_.emplace_back();
    pass.name = name;
    pass.record = std::move(record);
    return pass;
}

FrameGraph::Pass& FrameGraph::Pass::read(Texture texture, Usage usage)
{
    if (isWrite(usage) || usage == Usage::Discard)
        throw std::logic_error("Invalid texture read");
    accesses.push_back({texture, usage});
    return *this;
}

FrameGraph::Pass& FrameGraph::Pass::write(Texture texture, Usage usage)
{
    if (!isWrite(usage))
        throw std::logic_error("Invalid texture write");
    accesses.push_back({texture, usage});
    return *this;
}

void FrameGraph::present(Texture output)
{
    addPass("Present", {}).read(output, Usage::Present).sideEffect();
}

void FrameGraph::compile()
{
    // The first access must produce the contents unless they came from outside.
    // Each pass declares one usage per layer; internal transitions stay in the callback.
    for (uint32_t i = 0; i < passes_.size(); ++i)
    {
        auto& pass = passes_[i];
        for (const auto& [texture, usage] : pass.accesses)
        {
            auto& resource = resources_.at(texture.index);
            if (resource.last == i)
                throw std::logic_error(std::string("Conflicting uses in ") + pass.name + ": " +
                                       resource.name);
            if (isWrite(usage))
            {
                if (resource.last != UINT32_MAX)
                    throw std::logic_error(std::string("Write after use: ") + resource.name);
                resource.written = true;
                pass.required |= resource.imported.handle != VK_NULL_HANDLE;
            }
            else if (!resource.written && resource.initial == Usage::Discard &&
                     usage != Usage::DescriptorOnly)
                throw std::logic_error(std::string("Read before write: ") + resource.name);
            if (resource.imported.handle &&
                (usage == Usage::DepthAttachment || resource.initial == Usage::DepthAttachment ||
                 resource.initial == Usage::ShadowSample))
                resource.desc.aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
            resource.last = i;
        }
    }
    for (auto& resource : resources_)
        resource.last = UINT32_MAX;

    // Trace backwards from presentation, persistent writes and CPU readbacks.
    // With a single producer, a later live use is enough to keep the producer.
    for (uint32_t i = static_cast<uint32_t>(passes_.size()); i-- > 0;)
    {
        auto& pass = passes_[i];
        pass.active = pass.required;
        for (const auto& [texture, usage] : pass.accesses)
            if (isWrite(usage) && resources_[texture.index].last != UINT32_MAX)
                pass.active = true;
        if (!pass.active)
            continue;
        for (const auto& [texture, usage] : pass.accesses)
        {
            auto& resource = resources_[texture.index];
            resource.first = i;
            if (resource.last == UINT32_MAX)
                resource.last = i;
            // The first HDR transition must cover both metering and fragment sampling.
            if (usage == Usage::FragmentSample || usage == Usage::ComputeSample)
                resource.sampleStages |= imageState(usage).stages;
        }
    }
    allocateTextures();
    buildBarriers();
}

void FrameGraph::allocateTextures()
{
    pool_.beginFrame();
    for (uint32_t i = 0; i < passes_.size(); ++i)
    {
        const auto& pass = passes_[i];
        if (!pass.active)
            continue;
        // Lifetimes are inclusive. All inputs and outputs must coexist during this pass.
        for (const auto& access : pass.accesses)
        {
            auto& resource = resources_[access.texture.index];
            if (!resource.imported.handle && resource.first == i)
                resource.slot = pool_.acquire(resource.desc);
        }
        for (const auto& access : pass.accesses)
        {
            const auto& resource = resources_[access.texture.index];
            if (!resource.imported.handle && resource.last == i)
                pool_.release(resource.slot);
        }
    }
}

void FrameGraph::buildBarriers()
{
    // A new logical lifetime can still depend on reads or writes to the same physical image.
    struct State
    {
        Usage usage = Usage::Discard;
        VkPipelineStageFlags2 sampleStages{};
    };
    std::vector<State> states(pool_.size());
    for (auto& resource : resources_)
        if (resource.imported.handle)
        {
            resource.slot = static_cast<uint32_t>(states.size());
            states.push_back({resource.initial});
        }

    for (auto& pass : passes_)
    {
        if (!pass.active)
            continue;
        for (const auto& [texture, usage] : pass.accesses)
        {
            const auto& resource = resources_[texture.index];
            const auto previous = states[resource.slot];
            states[resource.slot] = {usage, resource.sampleStages};
            const auto before = imageState(previous.usage);
            const auto after = imageState(usage);
            if (!isWrite(previous.usage) && !isWrite(usage) && before.layout == after.layout)
                continue;

            VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
            // The first swapchain transition must wait at the acquire semaphore's stage.
            barrier.srcStageMask = resource.imported.handle && previous.usage == Usage::Discard
                                       ? VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT
                                       : before.stages;
            barrier.srcAccessMask = before.access;
            barrier.dstStageMask = after.stages;
            barrier.dstAccessMask = after.access;
            if (before.layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
                barrier.srcStageMask |= previous.sampleStages;
            if (after.layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
                barrier.dstStageMask |= resource.sampleStages;
            barrier.oldLayout = before.layout;
            barrier.newLayout = after.layout;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = image(texture).handle;
            barrier.subresourceRange = {resource.desc.aspect, 0, 1, resource.layer, 1};
            pass.barriers.push_back(barrier);
        }
    }
}

void FrameGraph::execute(VkCommandBuffer command, FrameProfiler& profiler) const
{
    profiler.beginGpu(command);
    // Close each interval just before the next pass. Include the final present barrier.
    const char* interval = nullptr;
    for (const auto& pass : passes_)
    {
        if (!pass.active)
            continue;
        // Keep adjacent filter stages in a single profiler interval.
        if (pass.record && interval && std::string_view(interval) != pass.name)
            profiler.endPass(command, interval);
        if (!pass.barriers.empty())
        {
            VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
            dependency.imageMemoryBarrierCount = static_cast<uint32_t>(pass.barriers.size());
            dependency.pImageMemoryBarriers = pass.barriers.data();
            vkCmdPipelineBarrier2(command, &dependency);
        }
        if (pass.record)
        {
            pass.record();
            interval = pass.name;
        }
    }
    if (interval)
        profiler.endPass(command, interval);
}
