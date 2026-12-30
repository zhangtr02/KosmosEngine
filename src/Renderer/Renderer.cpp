#include "Renderer.h"
#include "Assets/Model/ImportedModel.h"
#include "Assets/Textures/TextureDecoder.h"
#include "Assets/Textures/TextureLoader.h"
#include "Core/Time.h"
#include "Lighting/LightClusters.h"
#include "Lighting/SphericalHarmonics.h"
#include "Platform/Window.h"
#include "RenderPipeline.h"
#include "Vulkan/VulkanOverlay.h"
#include <algorithm>
#include <glm/matrix.hpp>

struct Renderer::Impl
{
    Impl(Window& window, JobSystem& jobs, RendererSettings& options, RendererConfig config);
    ~Impl() { destroy(); }
    void resetSceneHistory();
    void uploadModel(ModelId id, ImportedModel& model, TextureLoader& textures,
                     const ImportProgress& progress);
    void draw(const RenderScene& input, const SceneRenderSettings& rendering,
              const CameraView& cameraView, const RenderOptions& options, SceneTimings timings);
    void createSwapchain();
    void destroy();
    bool beginFrame(SceneTimings timings);
    void collectFrame(FrameContext& frame);
    void prepareInstances(PreparedFrame& prepared, std::span<const ModelInstance> instances);
    void prepareFrame(PreparedFrame& prepared, const RenderScene& input,
                      const SceneRenderSettings& rendering, const CameraView& cameraView,
                      VkExtent2D extent, const RenderOptions& options);

    Window& window_;
    RendererSettings& settings_;
    JobSystem& jobs_;
    VulkanContext context_;
    VulkanOverlay overlay_{context_.queueMutex};
    VulkanSwapchain swapchain_;
    FrameQueue frames_;
    FrameProfile lastProfile_;
    FrameHistory history_{context_};
    Environment environment_{context_};
    RenderPipeline pipeline_{context_,   frames_,   history_, environment_,
                             swapchain_, settings_, jobs_};
    ShadowCache shadowCache_;
    LightClusters clusters_;
    GpuTextureCache textures_{context_};
    GpuGeometryCache geometry_{context_};
    GpuModelCache models_{context_, textures_, geometry_};
    SceneRenderSettings sceneDefaults_;

    uint32_t cameraHistoryId_ = 0;
    glm::uvec2 framebufferSize_{};
    bool resized_ = false;
};

Renderer::Renderer(Window& window, JobSystem& jobs, RendererConfig config)
    : impl_(std::make_unique<Impl>(window, jobs, settings, config))
{
}
Renderer::~Renderer() = default;

bool Renderer::supportsMsaa(uint32_t samples) const
{
    return impl_->pipeline_.supportsMsaa(samples);
}
bool Renderer::supportsGpuDriven() const { return impl_->context_.supportsGpuDriven(); }
const FrameProfile& Renderer::lastFrame() const { return impl_->lastProfile_; }
RenderDeviceInfo Renderer::deviceInfo() const
{
    VkPhysicalDeviceProperties device;
    vkGetPhysicalDeviceProperties(impl_->context_.physicalDevice, &device);
    const auto extent = impl_->swapchain_.extent;
    return {device.deviceName,
            device.driverVersion,
            extent.width,
            extent.height,
            static_cast<uint32_t>(impl_->frames_.slots().size()),
            impl_->swapchain_.vsync()};
}

uint64_t Renderer::submissionCount() const { return impl_->frames_.nextSubmission() - 1; }

std::vector<FrameProfile> Renderer::collectPendingProfiles()
{
    auto& frames = impl_->frames_;
    frames.waitAll();
    std::vector<FrameProfile> completed;
    for (auto& slot : frames.slots())
    {
        if (!slot.profiler.current.submission)
            continue;
        impl_->collectFrame(slot);
        completed.push_back(lastFrame());
    }
    std::ranges::sort(completed, {}, &FrameProfile::submission);
    if (!completed.empty())
        impl_->lastProfile_ = completed.back();
    return completed;
}

const SceneRenderSettings& Renderer::sceneDefaults() const { return impl_->sceneDefaults_; }
VulkanOverlay& Renderer::overlay() { return impl_->overlay_; }
void Renderer::resetSceneHistory() { impl_->resetSceneHistory(); }
std::optional<uint32_t> Renderer::takePickResult() { return impl_->pipeline_.takePickResult(); }
bool Renderer::releaseModel(ModelId id) { return impl_->models_.release(id); }
void Renderer::uploadModel(ModelId id, ImportedModel& model, TextureLoader& textures,
                           const ImportProgress& progress)
{
    impl_->uploadModel(id, model, textures, progress);
}

void Renderer::draw(const RenderScene& input, const SceneRenderSettings& rendering,
                    const CameraView& camera, const RenderOptions& options, SceneTimings timings)
{
    impl_->draw(input, rendering, camera, options, timings);
}

Renderer::Impl::Impl(Window& window, JobSystem& jobs, RendererSettings& options,
                     RendererConfig config)
    : window_(window), settings_(options), jobs_(jobs), swapchain_(context_, config.vsync),
      frames_(context_, config.framesInFlight)
{
    try
    {
        context_.initialize(window_.nativeHandle());
        overlay_.instance = context_.instance;
        overlay_.physicalDevice = context_.physicalDevice;
        overlay_.device = context_.device;
        overlay_.queueFamily = context_.graphicsFamily;
        overlay_.queue = context_.graphicsQueue;
        frames_.initialize();
        environment_.initialize(frames_.current().command, sceneDefaults_);
        pipeline_.initialize(sceneDefaults_.whiteBalance);
        settings_.antiAliasing = pipeline_.supportsMsaa(4)   ? AntiAliasing::Msaa4x
                                 : pipeline_.supportsMsaa(2) ? AntiAliasing::Msaa2x
                                                             : AntiAliasing::Off;
        createSwapchain();
    }
    catch (...)
    {
        destroy();
        throw;
    }
}

void Renderer::Impl::createSwapchain()
{
    const auto previous = swapchain_.format;
    framebufferSize_ = window_.framebufferSize();
    swapchain_.recreate({framebufferSize_.x, framebufferSize_.y});
    pipeline_.swapchainChanged(previous);
    overlay_.format = swapchain_.format;
    overlay_.imageCount = static_cast<uint32_t>(swapchain_.images.size());
    resized_ = false;
}

void Renderer::Impl::resetSceneHistory()
{
    pipeline_.resetReadbacks();
    history_.reset();
    shadowCache_ = {};
}

void Renderer::Impl::uploadModel(ModelId id, ImportedModel& model, TextureLoader& textures,
                                 const ImportProgress& progress)
{
    if (progress)
        progress(ImportStage::UploadingGeometry);
    UploadCommands upload{context_};
    GpuModel replacement;
    try
    {
        replacement.geometry = geometry_.acquire(upload, model, progress);
        // Primitives belong to this model even when the packed buffer was already resident.
        if (replacement.geometry->instanceBase)
            for (auto& primitive : model.primitives)
                if (primitive.firstInstance)
                    primitive.firstInstance += replacement.geometry->instanceBase;
        replacement.primitives = std::move(model.primitives);
        auto& materials = replacement.materials;
        materials.definitions = std::move(model.materials);
        materials.textures =
            textures_.upload(upload, model.textures, materials.definitions, textures, progress);
        if (model.environment)
        {
            if (progress)
                progress(ImportStage::UploadingTextures);
            VkPhysicalDeviceProperties properties;
            vkGetPhysicalDeviceProperties(context_.physicalDevice, &properties);
            const auto environment =
                decodeEnvironment(*model.environment, properties.limits.maxImageDimension2D);
            constexpr auto format = VK_FORMAT_R32G32B32A32_SFLOAT;
            replacement.environment = context_.uploadImage(
                environment.radiance.data(), {environment.width, environment.height}, format,
                environment.radiance.size() * sizeof(glm::vec4),
                static_cast<uint32_t>(environment.mipOffsets.size()), upload.command, upload.fence,
                environment.mipOffsets);
            replacement.irradiance =
                environment_.createIrradianceBuffer(IrradianceSH::fromGltf(*model.environment));
        }
        if (progress)
            progress(ImportStage::Finalizing);
        pipeline_.createModelDescriptors(replacement, model.scene, upload);
        if (progress)
            progress(ImportStage::Finalizing);
        models_.insert(id, std::move(replacement));
    }
    catch (...)
    {
        models_.destroy(replacement);
        throw;
    }
}

void Renderer::Impl::prepareInstances(PreparedFrame& prepared,
                                      std::span<const ModelInstance> instances)
{
    auto& preparedInstances = prepared.instances;
    preparedInstances.reserve(instances.size());
    auto& jointCount = prepared.jointCount;
    auto& morphCount = prepared.morphCount;
    auto& materialCount = prepared.materialCount;
    for (const auto& instance : instances)
    {
        const auto& scene = *instance.model.scene;
        const auto& joints = instance.pose ? instance.pose->joints : scene.restJoints;
        const auto& weights = instance.pose ? instance.pose->morphWeights : scene.restWeights;
        const auto& materials = instance.pose ? instance.pose->materials : scene.restMaterials;
        if (joints.size() > UINT32_MAX - jointCount || weights.size() > UINT32_MAX - morphCount)
            throw std::runtime_error("Too many pose values in the scene");
        if (scene.gpuMaterialCount > (UINT32_MAX >> materialIndexShift) + 1u - materialCount)
            throw std::runtime_error("Too many GPU materials in the scene");
        preparedInstances.push_back(
            {&instance, instance.objectId, joints.empty() ? 0 : static_cast<uint32_t>(jointCount),
             weights.empty() ? 0 : static_cast<uint32_t>(morphCount),
             static_cast<uint32_t>(materialCount - 1), joints, weights, materials});
        jointCount += joints.size();
        morphCount += weights.size();
        materialCount += scene.gpuMaterialCount;
    }
    auto& frame = frames_.current();
    models_.prepareInstances(preparedInstances, frame.profiler.current, frames_.nextSubmission());
}

void Renderer::Impl::collectFrame(FrameContext& frame)
{
    pipeline_.collectReadbacks(frame);
    frame.profiler.collect(context_.device, lastProfile_);
}

bool Renderer::Impl::beginFrame(SceneTimings timings)
{
    if (window_.shouldClose() || window_.minimized())
        return false;
    if (resized_ || window_.framebufferSize() != framebufferSize_)
        createSwapchain();
    auto& frame = frames_.current();
    const double waitStart = monotonicSeconds();
    frame.wait();
    const double waitEnd = monotonicSeconds();
    models_.collectGarbage(frame.submission);
    collectFrame(frame);
    auto& profile = frame.profiler.current;
    profile.scene = timings;
    profile.geometry = geometry_.collectGarbage();
    profile.modelBufferBytes = profile.geometry.bytes;
    profile.materialTextures = textures_.collectGarbage();
    profile.modelTextureBytes = profile.materialTextures.bytes;
    profile.fenceMs = (waitEnd - waitStart) * 1000.0;
    profile.prepareMs = (monotonicSeconds() - waitEnd) * 1000.0;
    return true;
}

void Renderer::Impl::prepareFrame(PreparedFrame& prepared, const RenderScene& input,
                                  const SceneRenderSettings& rendering,
                                  const CameraView& cameraView, VkExtent2D extent,
                                  const RenderOptions& options)
{
    auto& frame = frames_.current();
    auto& profile = frame.profiler.current;
    const auto camera = buildRenderView(input.models, cameraView, {extent.width, extent.height});
    const auto& projection = camera.projection;
    auto& scene = prepared.scene;
    scene = GpuScene{projection * camera.view, glm::vec4(cameraView.position, 1.0f)};
    scene.debugView = options.debugView;
    scene.farPlane = camera.farPlane;
    const bool surfaceView = isSurfaceView(options.debugView);
    scene.cameraDepth = -glm::transpose(camera.view)[2];
    scene.cameraProjection = {1.0f / projection[0][0], -1.0f / projection[1][1], projection[2][2],
                              projection[3][2]};
    const bool reflections = rendering.ssr && !input.models.empty();
    if (!surfaceView)
    {
        if (!reflections && history_.currentColor().handle)
            frames_.waitAll();
        history_.prepare(scene, input.models, reflections, extent, settings_);
    }
    const auto lights = prepareLights(scene, input.lights, rendering, settings_,
                                      history_.exposure.multiplier(cameraView.settings.exposure));
    if (options.debugView != DebugView::Lit)
        scene.lighting.w = 0.0f; // Skip bloom for diagnostics.
    const double clusterStart = monotonicSeconds();
    clusters_.build(scene, camera, {extent.width, extent.height}, lights.local);
    profile.clusterMs = (monotonicSeconds() - clusterStart) * 1000.0;
    profile.localLights = scene.renderOptions.x;
    profile.clusters = scene.clusterGrid.x * scene.clusterGrid.y * scene.clusterGrid.z;
    profile.maxLightsPerCluster = clusters_.maxLights();
    frame.resources.uploadLights(lights.local, clusters_.records());
    const uint32_t gpuLimit = settings_.gpuDriven ? context_.maxCullingInputs : 0;
    const double renderableStart = monotonicSeconds();
    auto& renderables = prepared.renderables;
    renderables = prepareRenderables(prepared.instances, scene.viewProjection, gpuLimit, jobs_);
    const double shadowStart = monotonicSeconds();
    profile.renderableMs = (shadowStart - renderableStart) * 1000.0;
    prepared.shadows =
        shadowCache_.update(scene, renderables, camera, rendering, settings_, lights, jobs_);
    const double queueStart = monotonicSeconds();
    profile.shadowMs = (queueStart - shadowStart) * 1000.0;
    auto& draws = prepared.draws;
    draws = buildRenderQueue(renderables, camera.view);
    const bool surface = scene.ssrParams.z > 0.0f;
    if (gpuLimit)
        draws.batchOpaque(surface);
    profile.queueMs = (monotonicSeconds() - queueStart) * 1000.0;
    for (const auto& instance : prepared.instances)
        if (options.debugView == DebugView::Lit && instance.source->selected)
            draws.selectedId = instance.objectId;
    profile.visible = static_cast<uint32_t>(draws.opaque.size() + draws.transmissive.size() +
                                            draws.blended.size());
    profile.culled = draws.culled;
    if (draws.opaque.empty())
        scene.ssrParams = {};
    scene.renderOptions.w = !surfaceView && rendering.ssao && !draws.opaque.empty();
    draws.showObjectIds = options.debugView == DebugView::ObjectID;
    const auto pickPixel = options.pickPixel;
    if (pickPixel && uint32_t(pickPixel->x) < extent.width &&
        uint32_t(pickPixel->y) < extent.height)
        draws.pickPixel = pickPixel;
    scene.renderOptions.y = draws.selectedId;
    pipeline_.prepare(prepared);
}

void Renderer::Impl::draw(const RenderScene& input, const SceneRenderSettings& rendering,
                          const CameraView& cameraView, const RenderOptions& options,
                          SceneTimings timings)
{
    const auto& area = options.viewport;
    VkRect2D viewport{{area.origin.x, area.origin.y}, {area.size.x, area.size.y}};
    if (!beginFrame(timings))
        return;
    auto& frame = frames_.current();
    auto& profile = frame.profiler.current;
    const double prepareStart = monotonicSeconds();
    // A camera cut invalidates metering, reprojection and outstanding picks.
    if (cameraHistoryId_ != cameraView.historyId)
    {
        resetSceneHistory();
        cameraHistoryId_ = cameraView.historyId;
    }

    PreparedFrame prepared;
    // Consume completed Lit measurements, but never meter a surface visualization.
    const bool autoExposure = cameraView.settings.exposure.automatic && !input.models.empty();
    pipeline_.prepareTargets(viewport, autoExposure, options.debugView, rendering.whiteBalance);
    prepared.meterExposure = autoExposure && !isSurfaceView(options.debugView) &&
                             options.debugView != DebugView::Velocity;
    if (!frame.acquire(swapchain_))
    {
        createSwapchain();
        return;
    }
    // Only stamp model use once we know this frame has a presentation image.
    prepareInstances(prepared, input.models);
    prepareFrame(prepared, input, rendering, cameraView, viewport.extent, options);

    const double recordStart = monotonicSeconds();
    profile.prepareMs += (recordStart - prepareStart) * 1000.0 - profile.acquireMs;
    frame.beginCommands();
    pipeline_.record(prepared, viewport, overlay_.draw);
    frame.endCommands();
    profile.recordMs = (monotonicSeconds() - recordStart) * 1000.0;
    profile.memory = context_.allocator.stats();
    resized_ = frame.submitAndPresent(swapchain_);
    frame.metered = prepared.meterExposure;
    history_.commit(prepared.scene, input.models);
    frames_.advance();
}

void Renderer::Impl::destroy()
{
    if (!context_.device)
        return;
    vkDeviceWaitIdle(context_.device);
    models_.clear();
    geometry_.collectGarbage();
    textures_.collectGarbage();
    pipeline_.destroy();
    environment_.destroy();
    swapchain_.destroy();
    frames_.destroy();
}
