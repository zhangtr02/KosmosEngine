#include "RenderPipeline.h"
#include <algorithm>

void RenderPipeline::initialize(const WhiteBalance& balance)
{
    createShadowResources();
    // Allocate small persistent buffers after the large lighting images to limit fragmentation.
    frame_.resources.initialize();
    createDescriptors();
    updateColorLut(balance);
}

void RenderPipeline::swapchainChanged(VkFormat previous)
{
    destroyRenderTargets();
    if (!pipelines_.postprocessPipeline || previous != swapchain_.format)
    {
        vkDestroyPipeline(context_.device, pipelines_.postprocessPipeline, nullptr);
        pipelines_.postprocessPipeline = VK_NULL_HANDLE;
        createPipeline(PipelineType::Postprocess);
    }
}

void RenderPipeline::prepareTargets(VkRect2D& viewport, bool meterExposure,
                                    const WhiteBalance& balance)
{
    updateColorLut(balance);
    updateExposure(meterExposure);
    if (meterExposure && !exposureReadback_.mapped)
        createExposureMeter();
    viewport.offset.x = std::clamp(viewport.offset.x, 0, int32_t(swapchain_.extent.width - 1));
    viewport.offset.y = std::clamp(viewport.offset.y, 0, int32_t(swapchain_.extent.height - 1));
    viewport.extent.width = std::clamp(viewport.extent.width, 1u,
                                       swapchain_.extent.width - uint32_t(viewport.offset.x));
    viewport.extent.height = std::clamp(viewport.extent.height, 1u,
                                        swapchain_.extent.height - uint32_t(viewport.offset.y));
    const auto samples = supportsMsaa(settings_.msaaSamples)
                             ? static_cast<VkSampleCountFlagBits>(settings_.msaaSamples)
                             : VK_SAMPLE_COUNT_1_BIT;
    if (samples != sceneSamples_ || viewport.extent.width != sceneExtent_.width ||
        viewport.extent.height != sceneExtent_.height)
        configureRenderTargets(viewport.extent, samples);
}

void RenderPipeline::prepare(PreparedFrame& prepared)
{
    auto& draws = prepared.draws;
    const auto& scene = prepared.scene;
    const bool ssao = scene.renderOptions.w != 0;
    const bool ssr = scene.ssrParams.z > 0.0f;
    if (draws.hasBindless)
    {
        if (!pipelines_.bindlessPipelines.front())
            createPipeline(PipelineType::Bindless);
        if (ssr && !pipelines_.bindlessSurfacePipelines.front())
            createPipeline(PipelineType::BindlessSurface);
    }
    if ((!prepared.shadows.empty() || (ssao && !ssr)) && !pipelines_.depthPipelines.front())
        createPipeline(PipelineType::Depth);
    if (ssao && !pipelines_.ssaoFilter.pipeline)
        createPipeline(PipelineType::Ssao);
    if (ssr && !pipelines_.ssrPipeline)
    {
        createPipeline(PipelineType::Surface);
        createPipeline(PipelineType::HiZ);
        createPipeline(PipelineType::Ssr);
    }

    if (context_.supportsGpuDriven())
        culling_.prepare(context_, frame_.resources, pipelines_.frameLayout, draws, ssao || ssr);
    if (draws.needsPicking() && !pipelines_.pickingPipelines.front())
        createPipeline(PipelineType::Picking);
    picking_.prepare(context_.allocator, draws);
    if (scene.lighting.w > 0 && !pipelines_.bloomFilter.pipeline)
        createPipeline(PipelineType::Bloom);
    frame_.resources.uploadScene(scene);
    auto& profile = frame_.profiler.current;
    profile.frameBufferBytes = frame_.resources.bytes();
    profile.materialSamplers = samplers_.size();
}

void RenderPipeline::record(const PreparedFrame& prepared, VkRect2D region,
                            const std::function<void(VkCommandBuffer)>& overlay)
{
    const auto& scene = prepared.scene;
    const auto& draws = prepared.draws;
    const auto& shadows = prepared.shadows;
    const bool bloom = scene.lighting.w > 0;
    const uint32_t imageIndex = frame_.imageIndex;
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
    if (culling_.active())
        graph
            .addPass("Culling",
                     [&]
                     {
                         culling_.record(frame_.command, frame_.resources.set,
                                         scene.viewProjection);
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
    const auto current = history_.currentColor();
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
                         picking_.record(frame_.command, geometry_, sceneExtent_, draws,
                                         graph.image(ids).view, graph.image(pickDepth).view);
                     })
            .write(ids)
            .write(pickDepth, Usage::DepthAttachment);
    }

    if (prepared.meterExposure)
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
                         {0, 0, settings_.bloomThreshold, 1});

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
                         picking_.readback(frame_.command, graph.image(ids).handle,
                                           {draws.pickPixel->x, draws.pickPixel->y});
                     })
            .read(ids, Usage::TransferSource)
            .sideEffect();

    graph.present(output);
    graph.compile();
    frame_.profiler.current.textures = texturePool_.stats();

    // Metering and postprocessing share a set. Resolve all its views before either binds it.
    writeSampledImage(postprocessSet_, 0, graph.image(hdr).view, clampSampler_);
    writeSampledImage(postprocessSet_, 2, graph.image(bloom ? glow : hdr).view, clampSampler_);
    writeSampledImage(postprocessSet_, 3, graph.image(ids).view, VK_NULL_HANDLE);
    // Vulkan requires valid bindings even when the corresponding effect is disabled.
    const auto fallback = environment_.brdfLut.view;
    writeSampledImage(screenSet_, 0, ssao ? graph.image(ao).view : fallback, clampSampler_);
    writeSampledImage(screenSet_, 1, ssr ? graph.image(cameraDepth).view : fallback,
                      shadowSampler_);
    writeSampledImage(screenSet_, 2, ssr ? graph.image(surface).view : fallback, clampSampler_);
    writeSampledImage(screenSet_, 3, ssr ? graph.image(reflection).view : fallback, clampSampler_);

    graph.execute(frame_.command, frame_.profiler);
}

void RenderPipeline::destroy()
{
    pipelines_.destroy();
    culling_.destroy(context_.device);
    picking_.destroy(context_.allocator);
    vkDestroyPipeline(context_.device, meteringPipeline_, nullptr);
    vkDestroyDescriptorPool(context_.device, descriptorPool_, nullptr);
    context_.allocator.destroyBuffer(exposureReadback_);
    samplers_.destroy();
    vkDestroySampler(context_.device, shadowSampler_, nullptr);
    for (auto view : shadowLayers_)
        vkDestroyImageView(context_.device, view, nullptr);
    context_.destroyImage(shadowMap_);
    for (auto view : pointShadowFaces_)
        vkDestroyImageView(context_.device, view, nullptr);
    context_.destroyImage(pointShadowMap_);
    context_.destroyImage(spotShadowMap_);

    vkDestroySampler(context_.device, clampSampler_, nullptr);
    vkDestroySampler(context_.device, linearMipSampler_, nullptr);
    context_.destroyImage(colorLut_);
    destroyRenderTargets();
}

void RenderPipeline::createPipeline(PipelineType type)
{
    pipelines_.create(type, swapchain_.format, depthFormat_, sceneSamples_);
}
