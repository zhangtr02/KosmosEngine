#include "RenderPipeline.h"
#include <algorithm>
#include <utility>

void RenderPipeline::initialize(const WhiteBalance& balance)
{
    createShadowResources();
    // Allocate small persistent buffers after the large lighting images to limit fragmentation.
    emptyGeometry_ = context_.allocator.createBuffer(
        sizeof(glm::vec4), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, BufferMemory::Device);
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

void RenderPipeline::collectReadbacks(FrameContext& slot)
{
    culling_.collect(slot.resources, slot.profiler.current);
    // Preserve a completed click even if the editor did not poll before slot reuse.
    if (auto hit = slot.picking.takeResult(slot))
        completedPick_ = hit;
}

void RenderPipeline::resetPicking()
{
    completedPick_.reset();
    for (auto& slot : frames_.slots())
        slot.picking.reset();
}

void RenderPipeline::resetReadbacks()
{
    resetPicking();
    for (auto& slot : frames_.slots())
        slot.metered = false;
}

std::optional<uint32_t> RenderPipeline::takePickResult()
{
    for (auto& slot : frames_.slots())
        if (auto hit = slot.picking.takeResult(slot))
            return hit;
    return std::exchange(completedPick_, std::nullopt);
}

void RenderPipeline::prepareTargets(VkRect2D& viewport, bool meterExposure, DebugView view,
                                    const WhiteBalance& balance)
{
    updateColorLut(balance);
    updateExposure(meterExposure);
    if (meterExposure && !frame().resources.exposureReadback.mapped)
        createExposureMeter();
    viewport.offset.x = std::clamp(viewport.offset.x, 0, int32_t(swapchain_.extent.width - 1));
    viewport.offset.y = std::clamp(viewport.offset.y, 0, int32_t(swapchain_.extent.height - 1));
    viewport.extent.width = std::clamp(viewport.extent.width, 1u,
                                       swapchain_.extent.width - uint32_t(viewport.offset.x));
    viewport.extent.height = std::clamp(viewport.extent.height, 1u,
                                        swapchain_.extent.height - uint32_t(viewport.offset.y));
    const auto requested = view == DebugView::Velocity ? 1u : sampleCount(settings_.antiAliasing);
    const auto samples = supportsMsaa(requested) ? static_cast<VkSampleCountFlagBits>(requested)
                                                 : VK_SAMPLE_COUNT_1_BIT;
    if (samples != sceneSamples_ || viewport.extent.width != sceneExtent_.width ||
        viewport.extent.height != sceneExtent_.height)
        configureRenderTargets(viewport.extent, samples);
    else if (view != DebugView::Velocity && settings_.antiAliasing != AntiAliasing::Taa &&
             history_.currentTaa().handle)
    {
        frames_.waitAll();
        history_.releaseTemporalAA();
    }
}

void RenderPipeline::prepare(PreparedFrame& prepared)
{
    const auto previousModels = prepareMotion(prepared);
    frame().resources.uploadPose(prepared.instances, prepared.jointCount, prepared.morphCount,
                                 prepared.materialCount, history_.previousInstances(),
                                 previousModels);
    auto& draws = prepared.draws;
    const auto& scene = prepared.scene;
    const bool ssao = scene.renderOptions.w != 0;
    const bool ssr = scene.ssrParams.z > 0.0f;
    if (isSurfaceView(scene.debugView))
    {
        if (!pipelines_.debugMeshPipelines.front())
            createPipeline(PipelineType::DebugMesh);
        if (!draws.blended.empty() && !pipelines_.debugTransparentPipelines.front())
            createPipeline(PipelineType::DebugTransparent);
        if (draws.hasBindless && !pipelines_.debugBindlessPipelines.front())
            createPipeline(PipelineType::DebugBindless);
    }
    else if (draws.hasBindless)
    {
        if (!pipelines_.bindlessPipelines.front())
            createPipeline(PipelineType::Bindless);
        if (ssr && !pipelines_.bindlessSurfacePipelines.front())
            createPipeline(PipelineType::BindlessSurface);
    }
    if ((!prepared.shadows.empty() || (ssao && !ssr)) && !pipelines_.depthPipelines.front())
        createPipeline(PipelineType::Depth);
    if (ssao && !pipelines_.ssaoPipeline)
        createPipeline(PipelineType::Ssao);
    if (scene.taaEnabled && !pipelines_.taaPipeline)
        createPipeline(PipelineType::Taa);
    if (ssr && !pipelines_.ssrPipeline)
    {
        createPipeline(PipelineType::Surface);
        createPipeline(PipelineType::HiZ);
        createPipeline(PipelineType::Ssr);
    }

    if (context_.supportsGpuDriven())
        culling_.prepare(context_, frame().resources, pipelines_.frameLayout, draws, ssao || ssr);
    if (draws.needsPicking() && !pipelines_.pickingPipelines.front())
        createPipeline(PipelineType::Picking);
    // Only the latest click should change the editor selection.
    if (draws.pickPixel)
        resetPicking();
    frame().picking.prepare(context_.allocator, draws);
    if (scene.lighting.w > 0 && !pipelines_.bloomPipeline)
        createPipeline(PipelineType::Bloom);
    frame().resources.uploadScene(scene);
    auto& profile = frame().profiler.current;
    for (auto& slot : frames_.slots())
        profile.frameBufferBytes += slot.resources.bytes();
    profile.materialSamplers = samplers_.size();
}

void RenderPipeline::record(const PreparedFrame& prepared, VkRect2D region,
                            const std::function<void(VkCommandBuffer)>& overlay)
{
    const auto& scene = prepared.scene;
    const auto& draws = prepared.draws;
    const auto& shadows = prepared.shadows;
    const bool bloom = scene.lighting.w > 0;
    const uint32_t imageIndex = frame().imageIndex;
    using Usage = FrameGraph::Usage;
    // Keep one shared GPU image pool, shadow cache, transmission image and SSR history.
    // Order consecutive frames on the graphics queue without stalling CPU recording.
    if (frames_.slots().size() > 1)
    {
        VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        barrier.srcStageMask = barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependency.memoryBarrierCount = 1;
        dependency.pMemoryBarriers = &barrier;
        vkCmdPipelineBarrier2(frame().command, &dependency);
    }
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
                         culling_.record(frame().command, frame().resources.set,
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
        ao = addFilter(graph, "SSAO", pipelines_.ssaoPipeline, descriptors().ssao, cameraDepth,
                       aoFormat, shadowSampler_, scene.cameraProjection);
    if (ssr)
        reflection = addReflections(graph, cameraDepth, surface);

    // MSAA resolve, transmission mip generation and resuming with LOAD stay inside Forward.
    constexpr auto readableColor = sampledColor | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    const auto current = history_.currentColor();
    const auto hdr = current.handle
                         ? graph.importTexture("HDR", current, Usage::Discard)
                         : graph.createTexture("HDR", {sceneExtent_, hdrFormat, readableColor});
    const VkImageUsageFlags sceneDepthUsage =
        scene.taaEnabled ? depthUsage | VK_IMAGE_USAGE_SAMPLED_BIT : depthUsage;
    const auto depth =
        graph.createTexture("Scene depth", {sceneExtent_, depthFormat_, sceneDepthUsage,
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
                          recordForward(draws, scene, graph.image(hdr), graph.image(depth).view,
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
                         frame().picking.record(frame().command, geometry_, sceneExtent_, draws,
                                                graph.image(ids).view, graph.image(pickDepth).view);
                     })
            .write(ids)
            .write(pickDepth, Usage::DepthAttachment);
    }

    const auto velocity = addMotionVectors(graph, depth, prepared.moving);
    const auto resolved =
        scene.taaEnabled ? addTemporalAA(graph, hdr, depth, velocity, scene.taaHistoryValid) : hdr;
    if (prepared.meterExposure)
        graph
            .addPass("Metering",
                     [&]
                     {
                         recordExposureMeter();
                     })
            .read(resolved, Usage::ComputeSample)
            .sideEffect();

    FrameGraph::Texture glow;
    if (bloom)
        glow = addFilter(graph, "Bloom", pipelines_.bloomPipeline, descriptors().bloom, resolved,
                         hdrFormat, clampSampler_, {0, 0, settings_.bloomThreshold, 1});

    const auto output =
        graph.importTexture("Swapchain", {swapchain_.images[imageIndex]}, Usage::Discard);
    auto& post = graph.addPass("Post-process",
                               [&]
                               {
                                   recordPostprocess(imageIndex, region, overlay);
                               });
    post.read(resolved).write(output);
    // Without an outline only the descriptor layout matters. Clicks use the readback pass.
    post.read(ids, draws.needsFullPicking() ? Usage::FragmentSample : Usage::DescriptorOnly);

    // Bloom and buffer previews are mutually exclusive. Bind just the chosen image and
    // keep it alive until postprocessing, even if Forward was its last regular consumer.
    auto effect = resolved;
    if (bloom)
        effect = glow;
    else if (scene.debugView == DebugView::SSAO && ssao)
        effect = ao;
    else if ((scene.debugView == DebugView::SSR || scene.debugView == DebugView::SSRConfidence) &&
             ssr)
        effect = reflection;
    if (effect.index != resolved.index)
        post.read(effect);

    if (draws.pickPixel)
        graph
            .addPass("Readback",
                     [&]
                     {
                         frame().picking.readback(frame().command, graph.image(ids).handle,
                                                  {draws.pickPixel->x, draws.pickPixel->y});
                     })
            .read(ids, Usage::TransferSource)
            .sideEffect();

    graph.present(output);
    graph.compile();
    frame().profiler.current.textures = texturePool_.stats();

    // Metering and postprocessing share a set. Resolve all its views before either binds it.
    writeSampledImage(descriptors().postprocess, 0, graph.image(resolved).view, clampSampler_);
    writeSampledImage(descriptors().postprocess, 2, graph.image(effect).view, clampSampler_);
    writeSampledImage(descriptors().postprocess, 3, graph.image(ids).view, VK_NULL_HANDLE);
    // Vulkan requires valid bindings even when the corresponding effect is disabled.
    const auto fallback = environment_.brdfLut.view;
    writeSampledImage(descriptors().screen, 0, ssao ? graph.image(ao).view : fallback,
                      clampSampler_);
    writeSampledImage(descriptors().screen, 1, ssr ? graph.image(cameraDepth).view : fallback,
                      shadowSampler_);
    writeSampledImage(descriptors().screen, 2, ssr ? graph.image(surface).view : fallback,
                      clampSampler_);
    writeSampledImage(descriptors().screen, 3, ssr ? graph.image(reflection).view : fallback,
                      clampSampler_);

    graph.execute(frame().command, frame().profiler);
}

void RenderPipeline::destroy()
{
    pipelines_.destroy();
    culling_.destroy(context_.device);
    vkDestroyPipeline(context_.device, meteringPipeline_, nullptr);
    context_.allocator.destroyBuffer(emptyGeometry_);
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
