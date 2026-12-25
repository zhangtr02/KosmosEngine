#include "Renderer.h"
#include "Assets/Processing/TextureDecoder.h"
#include "Assets/Processing/TextureLoader.h"
#include "Lighting/SphericalHarmonics.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <glm/matrix.hpp>

Renderer::Renderer(GLFWwindow* window, JobSystem& jobs) : window_(window), jobs_(jobs)
{
    try
    {
        context_.initialize(window_);
        frame_.initialize();
        environment_.initialize(frame_.command, sceneDefaults_);
        pipeline_.initialize(sceneDefaults_.whiteBalance);
        settings.msaaSamples = supportsMsaa(4) ? 4 : supportsMsaa(2) ? 2 : 1;
        createSwapchain();
    }
    catch (...)
    {
        destroy();
        throw;
    }
}

Renderer::~Renderer() { destroy(); }

OverlayTarget Renderer::overlayTarget() const
{
    return {context_.instance,
            context_.physicalDevice,
            context_.device,
            context_.graphicsFamily,
            context_.graphicsQueue,
            swapchain_.format,
            static_cast<uint32_t>(swapchain_.images.size())};
}

void Renderer::createSwapchain()
{
    const auto previous = swapchain_.format;
    if (!swapchain_.recreate(window_))
        return;
    pipeline_.swapchainChanged(previous);
    glfwGetFramebufferSize(window_, &framebufferWidth_, &framebufferHeight_);
    resized_ = false;
}

void Renderer::resetSceneHistory()
{
    pipeline_.resetPicking();
    history_.reset();
    shadowCache_ = {};
}

void Renderer::uploadModel(ModelId id, ImportedModel& model, TextureLoader& textures,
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

std::vector<PreparedInstance> Renderer::prepareInstances(std::span<const ModelInstance> instances)
{
    std::vector<PreparedInstance> preparedInstances;
    preparedInstances.reserve(instances.size());
    size_t jointCount = 1; // Zero is reserved for rigid draws.
    size_t morphCount = 1;
    size_t materialCount = 1;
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
    frame_.resources.uploadPose(preparedInstances, jointCount, morphCount, materialCount);
    models_.prepareInstances(preparedInstances, frame_.profiler.current);
    return preparedInstances;
}

bool Renderer::beginFrame(SceneTimings timings)
{
    int width, height;
    glfwGetFramebufferSize(window_, &width, &height);
    while (width == 0 || height == 0 || glfwGetWindowAttrib(window_, GLFW_ICONIFIED))
    {
        if (glfwWindowShouldClose(window_))
            return false;
        glfwWaitEvents();
        glfwGetFramebufferSize(window_, &width, &height);
    }
    if (resized_ || width != framebufferWidth_ || height != framebufferHeight_)
        createSwapchain();
    if (glfwWindowShouldClose(window_))
        return false;
    const double waitStart = glfwGetTime();
    frame_.wait();
    const double waitEnd = glfwGetTime();
    models_.collectGarbage();
    // Finish the previous frame's counters before the profiler publishes them.
    pipeline_.collectCullingStats();
    frame_.profiler.collect(context_.device);
    auto& profile = frame_.profiler.current;
    profile.scene = timings;
    profile.geometry = geometry_.collectGarbage();
    profile.modelBufferBytes = profile.geometry.bytes;
    profile.materialTextures = textures_.collectGarbage();
    profile.modelTextureBytes = profile.materialTextures.bytes;
    profile.fenceMs = (waitEnd - waitStart) * 1000.0;
    profile.prepareMs = (glfwGetTime() - waitEnd) * 1000.0;
    return true;
}

void Renderer::prepareFrame(PreparedFrame& prepared, const RenderScene& input,
                            const SceneRenderSettings& rendering, const CameraView& cameraView,
                            VkExtent2D extent, std::optional<VkOffset2D> pickPixel)
{
    auto& profile = frame_.profiler.current;
    const auto camera = buildRenderView(input.models, cameraView, {extent.width, extent.height});
    const auto& projection = camera.projection;
    auto& scene = prepared.scene;
    scene = GpuScene{projection * camera.view, glm::vec4(cameraView.position, 1.0f)};
    scene.cameraDepth = -glm::transpose(camera.view)[2];
    scene.cameraProjection = {1.0f / projection[0][0], -1.0f / projection[1][1], projection[2][2],
                              projection[3][2]};
    history_.prepareReflections(scene, input.models, rendering.ssr, extent, settings);
    const auto lights = prepareLights(scene, input.lights, rendering, settings,
                                      history_.exposure.multiplier(cameraView.settings.exposure));
    const double clusterStart = glfwGetTime();
    clusters_.build(scene, camera, {extent.width, extent.height}, lights.local);
    profile.clusterMs = (glfwGetTime() - clusterStart) * 1000.0;
    profile.localLights = scene.renderOptions.x;
    profile.clusters = scene.clusterGrid.x * scene.clusterGrid.y * scene.clusterGrid.z;
    profile.maxLightsPerCluster = clusters_.maxLights();
    frame_.resources.uploadLights(lights.local, clusters_.records());
    const uint32_t gpuLimit = settings.gpuDriven ? context_.maxCullingInputs : 0;
    const double renderableStart = glfwGetTime();
    auto& renderables = prepared.renderables;
    renderables = prepareRenderables(prepared.instances, scene.viewProjection, gpuLimit, jobs_);
    const double shadowStart = glfwGetTime();
    profile.renderableMs = (shadowStart - renderableStart) * 1000.0;
    prepared.shadows =
        shadowCache_.update(scene, renderables, camera, rendering, settings, lights, jobs_);
    const double queueStart = glfwGetTime();
    profile.shadowMs = (queueStart - shadowStart) * 1000.0;
    auto& draws = prepared.draws;
    draws = buildRenderQueue(renderables, camera.view);
    const bool surface = scene.ssrParams.z > 0.0f;
    if (gpuLimit)
        draws.batchOpaque(surface);
    profile.queueMs = (glfwGetTime() - queueStart) * 1000.0;
    for (const auto& instance : prepared.instances)
        if (instance.source->selected)
            draws.selectedId = instance.objectId;
    profile.visible = static_cast<uint32_t>(draws.opaque.size() + draws.transmissive.size() +
                                            draws.blended.size());
    profile.culled = draws.culled;
    if (draws.opaque.empty())
        scene.ssrParams = {};
    scene.renderOptions.w = rendering.ssao && !draws.opaque.empty();
    if (pickPixel && uint32_t(pickPixel->x) < extent.width &&
        uint32_t(pickPixel->y) < extent.height)
        draws.pickPixel = glm::ivec2(pickPixel->x, pickPixel->y);
    scene.renderOptions.y = draws.selectedId;
    pipeline_.prepare(prepared);
}

void Renderer::draw(const RenderScene& input, const SceneRenderSettings& rendering,
                    const CameraView& cameraView, VkRect2D viewport,
                    const std::function<void(VkCommandBuffer)>& overlay,
                    std::optional<VkOffset2D> pickPixel, SceneTimings timings)
{
    if (!beginFrame(timings))
        return;
    auto& profile = frame_.profiler.current;
    const double prepareStart = glfwGetTime();
    // A camera cut invalidates metering, reprojection and outstanding picks.
    if (cameraHistoryId_ != cameraView.historyId)
    {
        resetSceneHistory();
        cameraHistoryId_ = cameraView.historyId;
    }

    PreparedFrame prepared;
    prepared.meterExposure = cameraView.settings.exposure.automatic && !input.models.empty();
    pipeline_.prepareTargets(viewport, prepared.meterExposure, rendering.whiteBalance);
    prepared.instances = prepareInstances(input.models);
    if (!frame_.acquire(swapchain_))
    {
        createSwapchain();
        return;
    }
    prepareFrame(prepared, input, rendering, cameraView, viewport.extent, pickPixel);

    const double recordStart = glfwGetTime();
    profile.prepareMs += (recordStart - prepareStart) * 1000.0 - profile.acquireMs;
    frame_.beginCommands();
    pipeline_.record(prepared, viewport, overlay);
    frame_.endCommands();
    profile.recordMs = (glfwGetTime() - recordStart) * 1000.0;
    profile.memory = context_.allocator.stats();
    resized_ = frame_.submitAndPresent(swapchain_);
    history_.commit(prepared.scene, input.models, prepared.meterExposure);
}

void Renderer::destroy()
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
    frame_.destroy();
}
