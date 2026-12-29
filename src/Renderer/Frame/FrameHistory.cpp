#include "FrameHistory.h"
#include "Renderer/RendererSettings.h"
#include "Renderer/ShaderTypes.h"
#include "Renderer/Vulkan/VulkanPipelines.h"
#include <algorithm>
#include <bit>
#include <glm/matrix.hpp>

void FrameHistory::reset()
{
    exposure.reset();
    reflections_.models.clear();
}

VulkanImage FrameHistory::currentColor() const
{
    auto color = reflections_.current.image;
    color.view = reflections_.current.attachment;
    return color;
}

void FrameHistory::commit(const GpuScene& scene, std::span<const ModelInstance> instances)
{
    // Forward may reuse the current attachment as scratch. Only swap in a real HDR frame.
    if (isSurfaceView(scene.debugView))
    {
        reflections_.models.clear();
        return;
    }
    if (reflections_.current.attachment)
    {
        std::swap(reflections_.current, reflections_.previous);
        reflections_.viewProjection = scene.viewProjection;
        reflections_.position = scene.cameraPosition;
        reflections_.forward = scene.cameraDepth;
        reflections_.models.clear();
        for (const auto& instance : instances)
            reflections_.models.push_back(instance.model.id);
    }
}

void FrameHistory::prepareReflections(GpuScene& scene, std::span<const ModelInstance> instances,
                                      bool enabled, VkExtent2D extent,
                                      const RendererSettings& settings)
{
    auto& history = reflections_;
    if (!enabled || instances.empty())
    {
        if (history.current.attachment)
            releaseReflections();
        return;
    }

    if (!history.current.attachment)
    {
        // Like Filament, omit the four coarsest levels but keep up to four on small targets.
        const uint32_t levels = std::bit_width(std::max(extent.width, extent.height));
        history.mipLevels = levels > 8 ? levels - 4 : std::min(levels, 4u);
        constexpr auto usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                               VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        for (auto* target : {&history.current, &history.previous})
        {
            target->image = context_.createImage(extent, hdrFormat, usage,
                                                 VK_IMAGE_ASPECT_COLOR_BIT, history.mipLevels);
            VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            view.image = target->image.handle;
            view.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view.format = hdrFormat;
            view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            checkVk(vkCreateImageView(context_.device, &view, nullptr, &target->attachment),
                    "Create HDR attachment view");
        }
    }

    // A camera cut or a different set of models makes reprojection unreliable.
    const bool sameScene = std::ranges::equal(history.models, instances, {}, {},
                                              [](const ModelInstance& i)
                                              {
                                                  return i.model.id;
                                              });
    const bool cameraCut =
        glm::dot(history.forward, glm::vec3(scene.cameraDepth)) < 0.707f ||
        glm::distance(history.position, glm::vec3(scene.cameraPosition)) > settings.ssrMaxDistance;
    if (sameScene && !cameraCut)
    {
        scene.previousViewProjection = history.viewProjection;
        scene.worldFromClip = glm::inverse(scene.viewProjection);
        scene.ssrParams = {settings.ssrThickness, settings.ssrBias, settings.ssrMaxDistance,
                           std::max(settings.ssrStride, 1.0f)};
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
