#include "Renderer/RenderPipeline.h"

namespace
{
constexpr auto sampledColor = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
}

FrameGraph::Texture RenderPipeline::addReflections(FrameGraph& graph,
                                                   FrameGraph::Texture cameraDepth,
                                                   FrameGraph::Texture surface)
{
    using Usage = FrameGraph::Usage;
    constexpr uint32_t tile = HIZ_TILE_SIZE;
    const VkExtent2D size{(halfExtent_.width + tile - 1) / tile,
                          (halfExtent_.height + tile - 1) / tile};
    const auto hiZ = graph.createTexture("Hi-Z", {size, hiZFormat, sampledColor});
    graph
        .addPass("Hi-Z",
                 [this, &graph, size, hiZ, cameraDepth]
                 {
                     writeSampledImage(hiZSet_, 0, graph.image(cameraDepth).view, shadowSampler_);
                     recordFullscreen(pipelines_.hiZPipeline, pipelines_.filterPipelineLayout,
                                      hiZSet_, graph.image(hiZ).view, size);
                 })
        .read(cameraDepth)
        .write(hiZ);

    const auto history =
        graph.importTexture("Previous HDR", history_.previousColor(), Usage::FragmentSample);
    // The graph tracks mip 0. The blits transition the rest of the chain for SSR.
    if (history_.mipLevels() > 1)
        graph
            .addPass("Mipmaps",
                     [this, &graph, history]
                     {
                         context_.blitMipmaps(graph.image(history), sceneExtent_, 0,
                                              history_.mipLevels(), frame_.command);
                     })
            .read(history, Usage::TransferSource)
            .sideEffect();

    const auto reflection =
        graph.createTexture("Reflections", {halfExtent_, hdrFormat, sampledColor});
    graph
        .addPass("SSR",
                 [this, &graph, hiZ, history, cameraDepth, surface, reflection]
                 {
                     writeSampledImage(ssrSet_, 0, graph.image(cameraDepth).view, shadowSampler_);
                     writeSampledImage(ssrSet_, 2, graph.image(surface).view, clampSampler_);
                     writeSampledImage(ssrSet_, 3, graph.image(hiZ).view, shadowSampler_);
                     writeSampledImage(ssrSet_, 4, graph.image(history).view, linearMipSampler_);
                     recordFullscreen(pipelines_.ssrPipeline, pipelines_.ssrPipelineLayout, ssrSet_,
                                      graph.image(reflection).view, halfExtent_);
                 })
        .read(cameraDepth)
        .read(surface)
        .read(hiZ)
        .read(history)
        .write(reflection);

    return reflection;
}
