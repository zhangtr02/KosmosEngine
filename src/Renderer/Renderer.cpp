#include "Renderer.h"
#include "Environment.h"
#include "ShaderTypes.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <cstring>
#include <glm/gtc/matrix_transform.hpp>

Renderer::Renderer(GLFWwindow* window) : window_(window)
{
    try
    {
        context_.initialize(window_);
        profiler_.initialize(context_.device, context_.timestampBits, context_.timestampPeriod);

        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pool.queueFamilyIndex = context_.graphicsFamily;
        checkVk(vkCreateCommandPool(context_.device, &pool, nullptr, &commandPool_),
                "Create command pool");
        VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool = commandPool_;
        allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = 1;
        checkVk(vkAllocateCommandBuffers(context_.device, &allocate, &commandBuffer_),
                "Allocate command buffer");

        createEnvironment();
        createShadowResources();
        createDescriptors();
        updateColorLut(sceneDefaults_.whiteBalance);

        VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        checkVk(vkCreateSemaphore(context_.device, &semaphore, nullptr, &acquired_),
                "Create acquire semaphore");
        VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        checkVk(vkCreateFence(context_.device, &fence, nullptr, &frameFence_),
                "Create frame fence");
        createSwapchain();
    }
    catch (...)
    {
        destroy();
        throw;
    }

    glfwSetWindowUserPointer(window_, this);
    glfwSetFramebufferSizeCallback(
        window_,
        [](GLFWwindow* window, int, int)
        {
            static_cast<Renderer*>(glfwGetWindowUserPointer(window))->resized_ = true;
        });
}

Renderer::~Renderer()
{
    glfwSetFramebufferSizeCallback(window_, nullptr);
    glfwSetWindowUserPointer(window_, nullptr);
    destroy();
}

OverlayTarget Renderer::overlayTarget() const
{
    return {context_.instance,
            context_.physicalDevice,
            context_.device,
            context_.graphicsFamily,
            context_.graphicsQueue,
            format_,
            static_cast<uint32_t>(images_.size())};
}

void Renderer::resetSceneHistory()
{
    pickPending_ = false;
    exposurePending_ = false;
    exposure_.reset();
    reflections_.models.clear();
    shadowCache_ = {};
}

void Renderer::prepareTargets(VkRect2D& viewport, bool meterExposure)
{
    updateExposure(meterExposure);
    if (meterExposure && !exposureMapped_)
        createExposureMeter();
    viewport.offset.x = std::clamp(viewport.offset.x, 0, int32_t(extent_.width - 1));
    viewport.offset.y = std::clamp(viewport.offset.y, 0, int32_t(extent_.height - 1));
    viewport.extent.width =
        std::clamp(viewport.extent.width, 1u, extent_.width - uint32_t(viewport.offset.x));
    viewport.extent.height =
        std::clamp(viewport.extent.height, 1u, extent_.height - uint32_t(viewport.offset.y));
    const auto samples = supportsMsaa(settings.msaaSamples)
                             ? static_cast<VkSampleCountFlagBits>(settings.msaaSamples)
                             : VK_SAMPLE_COUNT_1_BIT;
    if (samples != sceneSamples_ || viewport.extent.width != sceneExtent_.width ||
        viewport.extent.height != sceneExtent_.height)
        configureRenderTargets(viewport.extent, samples);
}

std::vector<RenderInstance> Renderer::prepareInstances(std::span<const ModelInstance> instances)
{
    std::vector<RenderInstance> drawInstances;
    drawInstances.reserve(instances.size());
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
        drawInstances.push_back({&instance, instance.objectId,
                                 joints.empty() ? 0 : static_cast<uint32_t>(jointCount),
                                 weights.empty() ? 0 : static_cast<uint32_t>(morphCount),
                                 static_cast<uint32_t>(materialCount - 1), joints, weights,
                                 materials});
        jointCount += joints.size();
        morphCount += weights.size();
        materialCount += scene.gpuMaterialCount;
    }
    uploadPose(drawInstances, jointCount, morphCount, materialCount);
    return drawInstances;
}

namespace
{
RenderView makeRenderView(std::span<const ModelInstance> instances, const glm::mat4& view,
                          const glm::vec3& cameraPosition, float nearPlane, VkRect2D viewport,
                          const SceneRenderSettings& settings)
{
    Aabb sceneBounds;
    if (instances.empty())
        sceneBounds.expand(glm::vec3(0));
    for (const auto& instance : instances)
    {
        const auto& bounds = instance.pose ? instance.pose->bounds : instance.model.bounds;
        sceneBounds.expand(bounds.transformed(instance.transform));
    }
    const auto boundsCenter = sceneBounds.center();
    const float boundsRadius = std::max(sceneBounds.radius(), 0.001f);
    const float cameraFar =
        glm::distance(cameraPosition, boundsCenter) + 2.0f * boundsRadius + 10.0f;
    // Swap the perspective limits to map the near plane to 1 and the far plane to 0.
    auto projection = glm::perspective(glm::radians(settings.verticalFovDegrees),
                                       float(viewport.extent.width) / float(viewport.extent.height),
                                       cameraFar, nearPlane);
    projection[1][1] *= -1.0f;
    return {view, projection, nearPlane, cameraFar, sceneBounds};
}
} // namespace

void Renderer::draw(const SceneInstances& input, const SceneRenderSettings& rendering,
                    const glm::mat4& view, const glm::vec3& cameraPosition, float nearPlane,
                    VkRect2D viewport, const std::function<void(VkCommandBuffer)>& overlay,
                    std::optional<VkOffset2D> pickPixel)
{
    const auto& instances = input.models;
    int width, height;
    glfwGetFramebufferSize(window_, &width, &height);
    while (width == 0 || height == 0 || glfwGetWindowAttrib(window_, GLFW_ICONIFIED))
    {
        if (glfwWindowShouldClose(window_))
            return;
        glfwWaitEvents();
        glfwGetFramebufferSize(window_, &width, &height);
    }
    if (resized_)
        createSwapchain();
    if (glfwWindowShouldClose(window_))
        return;
    const double waitStart = glfwGetTime();
    checkVk(vkWaitForFences(context_.device, 1, &frameFence_, VK_TRUE, UINT64_MAX),
            "Wait for frame");
    const double prepareStart = glfwGetTime();
    collectCulling();
    profiler_.collect(context_.device);
    collectModels(instances);
    auto& profile = profiler_.current;
    profile.fenceMs = (prepareStart - waitStart) * 1000.0;
    const bool meterExposure = rendering.exposure.automatic && !instances.empty();
    updateColorLut(rendering.whiteBalance);
    prepareTargets(viewport, meterExposure);
    auto drawInstances = prepareInstances(instances);
    uint32_t imageIndex;
    const double acquireStart = glfwGetTime();
    VkResult result = vkAcquireNextImageKHR(context_.device, swapchain_, UINT64_MAX, acquired_,
                                            VK_NULL_HANDLE, &imageIndex);
    profile.acquireMs = (glfwGetTime() - acquireStart) * 1000.0;
    if (result == VK_ERROR_OUT_OF_DATE_KHR)
    {
        createSwapchain();
        return;
    }
    const bool suboptimal = result == VK_SUBOPTIMAL_KHR;
    if (!suboptimal)
        checkVk(result, "Acquire swapchain image");

    const auto camera =
        makeRenderView(instances, view, cameraPosition, nearPlane, viewport, rendering);
    const auto& projection = camera.projection;
    GpuScene scene{projection * view, glm::vec4(cameraPosition, 1.0f)};
    scene.cameraDepth = -glm::transpose(camera.view)[2];
    scene.cameraProjection = {1.0f / projection[0][0], -1.0f / projection[1][1], projection[2][2],
                              projection[3][2]};
    prepareReflections(scene, instances, rendering.ssr);
    const auto lights = prepareLights(scene, input.lights, rendering, settings,
                                      exposure_.multiplier(rendering.exposure));
    const double clusterStart = glfwGetTime();
    clusters_.build(scene, camera, {sceneExtent_.width, sceneExtent_.height}, lights.local);
    profile.clusterMs = (glfwGetTime() - clusterStart) * 1000.0;
    profile.localLights = scene.renderOptions.x;
    profile.clusters = scene.clusterGrid.x * scene.clusterGrid.y * scene.clusterGrid.z;
    profile.maxLightsPerCluster = clusters_.maxLights();
    uploadLights(lights.local);
    const bool bloom = scene.lighting.w > 0.0f;
    double recordStart;
    {
        // The draw lists borrow models that the importer can append to on another thread.
        std::lock_guard lock(modelsMutex_);
        for (auto& instance : drawInstances)
        {
            const auto& model = *models_[instance.source->model.id.index].resources;
            instance.parts = model.draws;
            instance.definitions = model.materials;
            instance.indexedMaterials = model.indexedMaterials;
        }
        const uint32_t gpuLimit = settings.gpuDriven ? context_.maxCullingInputs : 0;
        auto renderables = prepareRenderables(drawInstances, scene.viewProjection, gpuLimit);
        const auto shadowUpdates =
            shadowCache_.update(scene, renderables, camera, rendering, settings, lights);
        auto draws = buildRenderQueue(renderables, view);
        const bool surface = scene.ssrParams.z > 0.0f;
        if (gpuLimit)
            draws.batchOpaque(surface);
        if (draws.hasBindless)
        {
            if (!bindlessPipelines_.front())
                createPipeline(PipelineType::Bindless);
            if (surface && !bindlessSurfacePipelines_.front())
                createPipeline(PipelineType::BindlessSurface);
        }
        for (const auto& instance : drawInstances)
            if (instance.source->selected)
                draws.selectedId = instance.objectId;
        profile.visible = static_cast<uint32_t>(draws.opaque.size() + draws.transmissive.size() +
                                                draws.blended.size());
        profile.culled = draws.culled;
        if (draws.opaque.empty())
            scene.ssrParams = {};
        const bool ssao = rendering.ssao && !draws.opaque.empty();
        const bool ssr = scene.ssrParams.z > 0.0f;
        if ((!shadowUpdates.empty() || (ssao && !ssr)) && !depthPipelines_.front())
            createPipeline(PipelineType::Depth);
        if (ssao && !ssao_.pipeline)
            createPipeline(PipelineType::Ssao);
        if (ssr && !ssrPipeline_)
        {
            createPipeline(PipelineType::Surface);
            createPipeline(PipelineType::HiZ);
            createPipeline(PipelineType::Ssr);
        }
        scene.renderOptions.w = ssao;
        if (pickPixel && uint32_t(pickPixel->x) < sceneExtent_.width &&
            uint32_t(pickPixel->y) < sceneExtent_.height)
            draws.pickPixel = glm::ivec2(pickPixel->x, pickPixel->y);
        if (supportsGpuDriven())
            prepareCulling(draws, ssao || ssr);
        if (draws.needsPicking())
            preparePicking(draws);
        scene.renderOptions.y = draws.selectedId;
        if (bloom && !bloom_.pipeline)
            createPipeline(PipelineType::Bloom);
        // The frame fence has completed; no GPU submission is reading this coherent memory.
        std::memcpy(sceneMapped_, &scene, sizeof(scene));
        recordStart = glfwGetTime();
        profile.prepareMs = (recordStart - prepareStart) * 1000.0 - profile.acquireMs;
        recordFrame(imageIndex, draws, viewport, bloom, meterExposure, scene, shadowUpdates,
                    overlay);
        pickPending_ = draws.pickPixel.has_value();
    }
    profile.recordMs = (glfwGetTime() - recordStart) * 1000.0;
    submitAndPresent(imageIndex, suboptimal, meterExposure);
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

void Renderer::submitAndPresent(uint32_t imageIndex, bool suboptimal, bool meterExposure)
{
    auto& profile = profiler_.current;
    VkResult result;
    const double submitStart = glfwGetTime();
    // Reset only after successful acquire, otherwise OUT_OF_DATE would leave an unsignaled fence.
    checkVk(vkResetFences(context_.device, 1, &frameFence_), "Reset frame fence");
    VkSemaphoreSubmitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    wait.semaphore = acquired_;
    wait.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSemaphoreSubmitInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    signal.semaphore = rendered_[imageIndex];
    signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkCommandBufferSubmitInfo command{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    command.commandBuffer = commandBuffer_;
    VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    submit.waitSemaphoreInfoCount = 1;
    submit.pWaitSemaphoreInfos = &wait;
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &command;
    submit.signalSemaphoreInfoCount = 1;
    submit.pSignalSemaphoreInfos = &signal;
    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &rendered_[imageIndex];
    present.swapchainCount = 1;
    present.pSwapchains = &swapchain_;
    present.pImageIndices = &imageIndex;
    {
        auto lock = lockQueues();
        checkVk(vkQueueSubmit2(context_.graphicsQueue, 1, &submit, frameFence_), "Submit frame");
        const double presentStart = glfwGetTime();
        profile.submitMs = (presentStart - submitStart) * 1000.0;
        exposurePending_ = meterExposure;
        result = vkQueuePresentKHR(context_.presentQueue, &present);
        profile.presentMs = (glfwGetTime() - presentStart) * 1000.0;
    }
    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR || suboptimal)
    {
        // Defer recreation until drawable dimensions are available on the next frame.
        resized_ = true;
        if (result != VK_ERROR_OUT_OF_DATE_KHR && result != VK_SUBOPTIMAL_KHR)
            checkVk(result, "Present frame");
    }
    else
        checkVk(result, "Present frame");
}

void Renderer::destroy()
{
    if (context_.device)
    {
        vkDeviceWaitIdle(context_.device);
        profiler_.destroy(context_.device);
        for (auto& slot : models_)
            if (slot.resources)
                destroyModel(*slot.resources);
        destroyPipelines(meshPipelines_);
        destroyPipelines(standardPipelines_);
        destroyPipelines(bindlessPipelines_);
        destroyPipelines(maskedPipelines_);
        destroyPipelines(transparentPipelines_);
        destroyPipelines(depthPipelines_);
        destroyPipelines(surfacePipelines_);
        destroyPipelines(bindlessSurfacePipelines_);
        vkDestroyPipeline(context_.device, opaqueSunDepth_, nullptr);
        destroyPipelines(pickingPipelines_);
        vkDestroyPipeline(context_.device, bloom_.pipeline, nullptr);
        vkDestroyPipeline(context_.device, ssao_.pipeline, nullptr);
        vkDestroyPipeline(context_.device, hiZPipeline_, nullptr);
        vkDestroyPipeline(context_.device, ssrPipeline_, nullptr);
        vkDestroyPipeline(context_.device, postprocessPipeline_, nullptr);
        vkDestroyPipeline(context_.device, meteringPipeline_, nullptr);
        vkDestroyPipeline(context_.device, culling_.pipeline, nullptr);
        vkDestroyPipeline(context_.device, culling_.compactPipeline, nullptr);
        vkDestroyPipelineLayout(context_.device, culling_.layout, nullptr);
        vkDestroyPipelineLayout(context_.device, pipelineLayout_, nullptr);
        vkDestroyPipelineLayout(context_.device, filterPipelineLayout_, nullptr);
        vkDestroyPipelineLayout(context_.device, ssrPipelineLayout_, nullptr);
        vkDestroyPipelineLayout(context_.device, postprocessPipelineLayout_, nullptr);
        vkDestroyDescriptorPool(context_.device, descriptorPool_, nullptr);
        vkDestroyDescriptorSetLayout(context_.device, descriptorLayout_, nullptr);
        vkDestroyDescriptorSetLayout(context_.device, materialTableLayout_, nullptr);
        vkDestroyDescriptorSetLayout(context_.device, frameLayout_, nullptr);
        vkDestroyDescriptorSetLayout(context_.device, screenLayout_, nullptr);
        vkDestroyDescriptorSetLayout(context_.device, ssrDescriptorLayout_, nullptr);
        vkDestroyDescriptorSetLayout(context_.device, filterDescriptorLayout_, nullptr);
        vkDestroyDescriptorSetLayout(context_.device, postprocessDescriptorLayout_, nullptr);
        if (sceneMapped_)
            vkUnmapMemory(context_.device, sceneBuffer_.memory);
        sceneMapped_ = nullptr;
        context_.destroyBuffer(sceneBuffer_);
        if (exposureMapped_)
            vkUnmapMemory(context_.device, exposureReadback_.memory);
        context_.destroyBuffer(exposureReadback_);
        context_.destroyBuffer(pickReadback_);
        context_.destroyBuffer(lightBuffer_);
        context_.destroyBuffer(clusterBuffer_);
        context_.destroyBuffer(jointBuffer_);
        context_.destroyBuffer(morphWeightBuffer_);
        context_.destroyBuffer(materialBuffer_);
        if (!culling_.groups.empty())
            vkUnmapMemory(context_.device, culling_.stats.memory);
        context_.destroyBuffer(culling_.stats);
        context_.destroyBuffer(culling_.inputs);
        context_.destroyBuffer(culling_.commands);
        context_.destroyBuffer(culling_.batches);
        context_.destroyBuffer(emptyGeometryBuffer_);
        vkDestroySampler(context_.device, sampler_, nullptr);
        vkDestroySampler(context_.device, shadowSampler_, nullptr);
        for (auto view : shadowLayers_)
            vkDestroyImageView(context_.device, view, nullptr);
        context_.destroyImage(shadowMap_);
        for (auto view : pointShadowFaces_)
            vkDestroyImageView(context_.device, view, nullptr);
        context_.destroyImage(pointShadowMap_);
        context_.destroyImage(spotShadowMap_);
        vkDestroySampler(context_.device, environmentSampler_, nullptr);
        vkDestroySampler(context_.device, clampSampler_, nullptr);
        vkDestroySampler(context_.device, linearMipSampler_, nullptr);
        context_.destroyImage(environment_);
        context_.destroyBuffer(irradiance_);
        context_.destroyImage(prefilteredEnvironment_);
        context_.destroyImage(prefilteredSheen_);
        context_.destroyImage(brdfLut_);
        context_.destroyImage(colorLut_);
        destroySwapchain();
        vkDestroyFence(context_.device, frameFence_, nullptr);
        vkDestroySemaphore(context_.device, acquired_, nullptr);
        vkDestroyCommandPool(context_.device, commandPool_, nullptr);
    }
}
