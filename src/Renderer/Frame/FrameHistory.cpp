#include "FrameHistory.h"
#include "Renderer/RendererSettings.h"
#include "Renderer/ShaderTypes.h"
#include "Renderer/Vulkan/VulkanPipelines.h"
#include <algorithm>
#include <bit>
#include <glm/matrix.hpp>

namespace
{
float halton(uint32_t index, uint32_t base)
{
    float value = 0.0f;
    float weight = 1.0f;
    while (index)
    {
        weight /= float(base);
        value += float(index % base) * weight;
        index /= base;
    }
    return value;
}
} // namespace

void FrameHistory::reset()
{
    exposure.reset();
    camera_.models.clear();
    taa_.instances.clear();
    taa_.valid = false;
}

VulkanImage FrameHistory::currentColor() const
{
    auto color = reflections_.current.image;
    color.view = reflections_.current.attachment;
    return color;
}

void FrameHistory::commit(const GpuScene& scene, std::span<const ModelInstance> instances)
{
    // Advance in submission order, independently of the rotating frame slots.
    taa_.valid = scene.taaEnabled != 0;
    if (taa_.valid)
    {
        taa_.velocityView = scene.debugView == DebugView::Velocity;
        taa_.instances.resize(instances.size());
        for (size_t i = 0; i < instances.size(); ++i)
        {
            auto& previous = taa_.instances[i];
            const auto& instance = instances[i];
            previous.transform = instance.transform;
            const auto* pose = instance.pose;
            const auto revision = pose ? pose->revision : 0;
            if (previous.revision == revision)
                continue;
            previous.revision = revision;
            if (pose)
            {
                previous.nodes = pose->world;
                previous.joints = pose->joints;
                previous.weights = pose->morphWeights;
                previous.visibility = pose->visibility;
            }
            else
                previous = PreviousInstance{instance.transform};
        }
        std::swap(taa_.current, taa_.previous);
        taa_.sampleIndex = (taa_.sampleIndex + 1) % 16;
    }

    camera_.models.clear();
    if (isSurfaceView(scene.debugView))
        return; // Forward used the raw HDR attachment as scratch.
    if (reflections_.current.attachment)
        std::swap(reflections_.current, reflections_.previous);
    if (reflections_.current.attachment || taa_.valid)
    {
        camera_.viewProjection = scene.viewProjection;
        camera_.jitter = scene.jitter;
        camera_.position = scene.cameraPosition;
        camera_.forward = scene.cameraDepth;
        for (const auto& instance : instances)
            camera_.models.push_back(
                {instance.model.id, instance.objectId, instance.materialVariant});
    }
}

void FrameHistory::prepare(GpuScene& scene, std::span<const ModelInstance> instances,
                           bool reflections, VkExtent2D extent, const RendererSettings& settings)
{
    const bool hasReflections = reflections_.current.attachment != VK_NULL_HANDLE;
    if (!reflections && hasReflections)
        releaseReflections();
    if (reflections && !hasReflections)
        allocateReflections(extent);

    const bool velocityView = scene.debugView == DebugView::Velocity;
    const bool temporal =
        !instances.empty() && (velocityView || (settings.antiAliasing == AntiAliasing::Taa &&
                                                scene.debugView == DebugView::Lit));
    if (!temporal && !reflections)
        return;

    const float travel = glm::distance(camera_.position, glm::vec3(scene.cameraPosition));
    const bool sameView = glm::dot(camera_.forward, glm::vec3(scene.cameraDepth)) >= 0.707f &&
                          std::ranges::equal(camera_.models, instances,
                                             [](const auto& id, const ModelInstance& i)
                                             {
                                                 return id.model == i.model.id &&
                                                        id.object == i.objectId &&
                                                        id.variant == i.materialVariant;
                                             });
    const bool useSSR =
        reflections && hasReflections && sameView && travel <= settings.ssrMaxDistance;
    if (useSSR)
    {
        scene.ssrParams = {settings.ssrThickness, settings.ssrBias, settings.ssrMaxDistance,
                           std::max(settings.ssrStride, 1.0f)};
    }
    if (temporal)
    {
        if (!taa_.current.handle)
        {
            constexpr auto usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            for (auto* image : {&taa_.current, &taa_.previous})
                *image = context_.createImage(extent, hdrFormat, usage, VK_IMAGE_ASPECT_COLOR_BIT);
        }
        scene.taaEnabled = 1;
        // A camera teleport must also invalidate TAA when SSR is disabled.
        constexpr float cameraCutDistance = 3.0f;
        scene.taaHistoryValid = taa_.valid && taa_.velocityView == velocityView && sameView &&
                                travel <= cameraCutDistance;
        if (!scene.taaHistoryValid)
            taa_.sampleIndex = 0;
        if (!velocityView)
        {
            const auto index = taa_.sampleIndex + 1;
            scene.jitter = (glm::vec2(halton(index, 2), halton(index, 3)) - 0.5f) /
                           glm::vec2(extent.width, extent.height);
        }
    }
    if (useSSR || scene.taaHistoryValid)
    {
        scene.previousJitter = camera_.jitter;
        scene.previousViewProjection = camera_.viewProjection;
        scene.worldFromClip = glm::inverse(scene.viewProjection);
    }
}

void FrameHistory::releaseTemporalAA()
{
    context_.destroyImage(taa_.current);
    context_.destroyImage(taa_.previous);
    taa_ = {};
}

void FrameHistory::allocateReflections(VkExtent2D extent)
{
    auto& history = reflections_;
    // Like Filament, omit the four coarsest levels but keep up to four on small targets.
    const uint32_t levels = std::bit_width(std::max(extent.width, extent.height));
    history.mipLevels = levels > 8 ? levels - 4 : std::min(levels, 4u);
    constexpr auto usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                           VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    for (auto* target : {&history.current, &history.previous})
    {
        target->image = context_.createImage(extent, hdrFormat, usage, VK_IMAGE_ASPECT_COLOR_BIT,
                                             history.mipLevels);
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = target->image.handle;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = hdrFormat;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        checkVk(vkCreateImageView(context_.device, &view, nullptr, &target->attachment),
                "Create HDR attachment view");
    }
}

void FrameHistory::releaseReflections()
{
    for (auto* target : {&reflections_.current, &reflections_.previous})
    {
        vkDestroyImageView(context_.device, target->attachment, nullptr);
        context_.destroyImage(target->image);
    }
    reflections_ = {};
}
