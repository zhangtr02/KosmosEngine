#include "Renderer/Renderer.h"
#include "Renderer/ShaderTypes.h"

void Renderer::recordFrame(uint32_t imageIndex, const RenderQueue& draws, VkRect2D region,
                           bool bloom, bool meterExposure, const GpuScene& scene,
                           const ShadowUpdates& shadows,
                           const std::function<void(VkCommandBuffer)>& overlay)
{
    checkVk(vkResetCommandBuffer(commandBuffer_, 0), "Reset command buffer");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    checkVk(vkBeginCommandBuffer(commandBuffer_, &begin), "Begin command buffer");

    using Usage = FrameGraph::Usage;
    FrameGraph graph(texturePool_);

    // Only dirty layers need transitions. All cached layers stay in shadow-sampling layout.
    std::vector<FrameGraph::Texture> shadowLayers;
    const auto addShadows = [&](const char* name, const std::vector<ShadowPass>& layers)
    {
        if (layers.empty())
            return;
        auto& pass = graph.addPass(name,
                                   [this, &layers]
                                   {
                                       for (const auto& layer : layers)
                                           recordDepth(layer.draws, layer.type, layer.layer);
                                   });
        for (const auto& layer : layers)
        {
            const auto& image = layer.type == DepthPass::Directional ? shadowMap_
                                : layer.type == DepthPass::Point     ? pointShadowMap_
                                                                     : spotShadowMap_;
            auto texture = graph.importTexture(name, image, Usage::ShadowSample, layer.layer);
            pass.write(texture, Usage::DepthAttachment);
            shadowLayers.push_back(texture);
        }
    };
    addShadows("Directional shadows", shadows.sun);
    addShadows(shadows.localIsSpot ? "Spot shadows" : "Point shadows", shadows.local);

    // Buffer dependencies are synchronized inside the pass. The graph tracks images.
    if (culling_.count)
        graph
            .addPass("Culling",
                     [&]
                     {
                         recordCulling(scene.viewProjection);
                     })
            .sideEffect();

    constexpr auto sampledColor = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    constexpr auto depthUsage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    const bool ssao = scene.renderOptions.w != 0;
    const bool ssr = scene.ssrParams.z > 0.0f;
    FrameGraph::Texture cameraDepth, ao, surface, reflection;
    if (ssao || ssr)
    {
        cameraDepth = graph.createTexture("Camera depth", {halfExtent_, depthFormat_,
                                                           depthUsage | VK_IMAGE_USAGE_SAMPLED_BIT,
                                                           VK_IMAGE_ASPECT_DEPTH_BIT});
        auto& pass = graph.addPass(
            "Depth",
            [&]
            {
                recordDepth(draws.opaque, DepthPass::Camera, 0, graph.image(cameraDepth).view,
                            ssr ? graph.image(surface).view : VK_NULL_HANDLE);
            });
        pass.write(cameraDepth, Usage::DepthAttachment);
        if (ssr)
        {
            surface =
                graph.createTexture("Normal + roughness", {halfExtent_, hdrFormat, sampledColor});
            pass.write(surface);
        }
    }
    if (ssao)
        ao = addFilter(graph, "SSAO", pipelines_.ssaoFilter, cameraDepth, aoFormat, shadowSampler_,
                       scene.cameraProjection);
    if (ssr)
        reflection = addReflections(graph, cameraDepth, surface);

    // MSAA resolve, transmission mip generation and resuming with LOAD stay inside Forward.
    constexpr auto readableColor = sampledColor | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    auto current = reflections_.current.image;
    current.view = reflections_.current.attachment;
    const auto hdr = current.handle
                         ? graph.importTexture("HDR", current, Usage::Discard)
                         : graph.createTexture("HDR", {sceneExtent_, hdrFormat, readableColor});
    const auto depth =
        graph.createTexture("Scene depth", {sceneExtent_, depthFormat_, depthUsage,
                                            VK_IMAGE_ASPECT_DEPTH_BIT, sceneSamples_});
    const bool multisampled = sceneSamples_ != VK_SAMPLE_COUNT_1_BIT;
    FrameGraph::Texture msaa;
    if (multisampled)
        msaa = graph.createTexture("MSAA color", {sceneExtent_, hdrFormat, msaaColorUsage,
                                                  VK_IMAGE_ASPECT_COLOR_BIT, sceneSamples_});
    auto& forward =
        graph.addPass("Forward",
                      [&]
                      {
                          recordForward(draws, graph.image(hdr), graph.image(depth).view,
                                        multisampled ? graph.image(msaa).view : VK_NULL_HANDLE);
                      });
    for (auto layer : shadowLayers)
        forward.read(layer, Usage::ShadowSample);
    if (ssao)
        forward.read(ao);
    if (ssr)
        forward.read(cameraDepth).read(surface).read(reflection);
    forward.write(hdr).write(depth, Usage::DepthAttachment);
    if (multisampled)
        forward.write(msaa);

    // The postprocess shader still needs a valid integer descriptor without a selection.
    const auto idSize = draws.needsPicking() ? sceneExtent_ : VkExtent2D{1, 1};
    const auto ids = graph.createTexture("Object IDs", {idSize, objectIdFormat, readableColor});
    if (draws.needsPicking())
    {
        const auto pickDepth = graph.createTexture(
            "Picking depth", {sceneExtent_, depthFormat_, depthUsage, VK_IMAGE_ASPECT_DEPTH_BIT});
        graph
            .addPass("Picking",
                     [&, pickDepth]
                     {
                         recordPicking(draws, graph.image(ids).view, graph.image(pickDepth).view);
                     })
            .write(ids)
            .write(pickDepth, Usage::DepthAttachment);
    }

    if (meterExposure)
        graph
            .addPass("Metering",
                     [&]
                     {
                         recordExposureMeter();
                     })
            .read(hdr, Usage::ComputeSample)
            .sideEffect();

    FrameGraph::Texture glow;
    if (bloom)
        glow = addFilter(graph, "Bloom", pipelines_.bloomFilter, hdr, hdrFormat, clampSampler_,
                         {0, 0, settings.bloomThreshold, 1});

    const auto output =
        graph.importTexture("Swapchain", {swapchain_.images[imageIndex]}, Usage::Discard);
    auto& post = graph.addPass("Post-process",
                               [&]
                               {
                                   recordPostprocess(imageIndex, region, overlay);
                               });
    post.read(hdr).write(output);
    // Without an outline only the descriptor layout matters. Clicks use the readback pass.
    post.read(ids, draws.selectedId ? Usage::FragmentSample : Usage::DescriptorOnly);
    if (bloom)
        post.read(glow);

    if (draws.pickPixel)
        graph
            .addPass("Readback",
                     [&]
                     {
                         recordPickCopy(graph.image(ids).handle,
                                        {draws.pickPixel->x, draws.pickPixel->y});
                     })
            .read(ids, Usage::TransferSource)
            .sideEffect();

    graph.present(output);
    graph.compile();
    profiler_.current.textures = texturePool_.stats();

    // Metering and postprocessing share a set. Resolve all its views before either binds it.
    writeSampledImage(postprocessSet_, 0, graph.image(hdr).view, clampSampler_);
    writeSampledImage(postprocessSet_, 2, graph.image(bloom ? glow : hdr).view, clampSampler_);
    writeSampledImage(postprocessSet_, 3, graph.image(ids).view, VK_NULL_HANDLE);
    // Vulkan requires valid bindings even when the corresponding effect is disabled.
    const auto fallback = brdfLut_.view;
    writeSampledImage(screenSet_, 0, ssao ? graph.image(ao).view : fallback, clampSampler_);
    writeSampledImage(screenSet_, 1, ssr ? graph.image(cameraDepth).view : fallback,
                      shadowSampler_);
    writeSampledImage(screenSet_, 2, ssr ? graph.image(surface).view : fallback, clampSampler_);
    writeSampledImage(screenSet_, 3, ssr ? graph.image(reflection).view : fallback, clampSampler_);

    graph.execute(commandBuffer_, profiler_);
    checkVk(vkEndCommandBuffer(commandBuffer_), "End command buffer");
}
