#include "VulkanRenderer.h"

#include "SphericalHarmonics.h"
#include "TextureImporter.h"

#include <GLFW/glfw3.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <iostream>
#include <iterator>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>

namespace
{
constexpr VkFormat objectIdFormat = VK_FORMAT_R32_UINT;
constexpr VkFormat hdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkFormat aoFormat = VK_FORMAT_R16G16_SFLOAT; // Visibility and linear view depth.
constexpr uint32_t meteringGroups = 512;
constexpr size_t exposureReadbackBytes = meteringGroups * sizeof(glm::vec2);
constexpr VkImageUsageFlags msaaColorUsage =
    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
constexpr VkExtent2D shadowExtent{2048, 2048};
constexpr VkExtent2D pointShadowExtent{512, 512};
constexpr int spotShadowView = -1 - RenderSettings::maxShadowCascades;
constexpr int cameraDepthView = spotShadowView - 1;
constexpr float maxSpotShadowAngle = 80.0f;
constexpr size_t maxPunctualLights = 8;
constexpr uint32_t blendFlag = 1, unlitFlag = 2, flatMorphNormalsFlag = 4, deriveTangentFlag = 8,
                   animatedUvFlag = 16, nonTriangleFlag = 32, noNormalsFlag = 64,
                   bc5NormalFlag = 128, authoredIblFlag = 256, materialIndexShift = 9;
constexpr uint32_t advancedTextureBase = 14;
constexpr uint32_t materialBindingCount =
    advancedTextureBase + MaterialTextureCount - BaseTextureCount;
constexpr uint32_t materialSamplerCount = materialBindingCount - 3; // Scene, SH and geometry buffers.

struct PushConstants
{
    glm::mat4 model;
    glm::vec4 baseColorFactor;
    glm::vec4 materialParams; // Normal scale, metallic factor, roughness factor, AO strength.
    glm::vec3 emissiveFactor; // Linear RGB, including material strength and the UI multiplier.
    uint32_t jointOffset;
    float alphaCutoff;
    int32_t shadowViewOrObjectId; // Picking reuses the depth view slot in the 128-byte block.
    uint32_t flags;     // Surface flags in the low bits, material buffer index above them.
    uint32_t morphWeightOffset;
};
static_assert(sizeof(PushConstants) == 128 && offsetof(PushConstants, baseColorFactor) == 64 &&
              offsetof(PushConstants, materialParams) == 80 &&
              offsetof(PushConstants, emissiveFactor) == 96 &&
              offsetof(PushConstants, jointOffset) == 108 &&
              offsetof(PushConstants, alphaCutoff) == 112 &&
              offsetof(PushConstants, morphWeightOffset) == 124);
static_assert(sizeof(MorphDelta) == 48);

struct UvTransform
{
    glm::vec4 axes;
    glm::vec4 offset;
};
struct GpuMaterial
{
    std::array<UvTransform, MaterialTextureCount> uv;
    AdvancedMaterial advanced;
};
static_assert(sizeof(UvTransform) == 32 && sizeof(AdvancedMaterial) == 160 &&
              sizeof(GpuMaterial) == 800);

struct LightData
{
    glm::vec4 positionRange;
    glm::vec4 colorIntensity{0.0f};
    glm::vec4 directionType;
    glm::vec4 cone; // Inner/outer cosine, distance decay exponent, unused W.
};
static_assert(sizeof(LightData) == 64 && offsetof(LightData, colorIntensity) == 16 &&
              offsetof(LightData, directionType) == 32 && offsetof(LightData, cone) == 48);

struct SceneData
{
    glm::mat4 viewProjection;
    glm::vec4 cameraPosition;
    glm::vec4 lighting{}; // Diffuse IBL, exposure, specular IBL, Bloom; set from RenderSettings.
    std::array<glm::mat4, RenderSettings::maxShadowCascades> directionalViewProjections{};
    glm::vec4 cameraDepth{};     // Dot with world position to get positive view-space depth.
    glm::vec4 cascadeEnds{};     // Far edge of each cascade in view-space units.
    glm::vec4 cascadeBias{};     // World-space bias converted to each cascade's depth units.
    glm::vec4 cascadeTexelSize{}; // World-space texel size for receiver normal bias.
    glm::vec4 shadowParams;      // Directional shadow index, normal bias, PCF radius, shadow far.
    std::array<LightData, maxPunctualLights> lights{};
    glm::vec4 localShadowParams;     // Light index (-1 disables), world-space bias, unused ZW.
    glm::vec4 localShadowProjection; // 2D enabled, tangent of outer half-angle, far plane, unused W.
    std::array<glm::mat4, 6> pointViewProjections;
    glm::mat4 spotViewProjection;
    glm::uvec4 renderOptions{}; // Light count, selected object ID, cascade count, SSAO enabled.
    glm::mat4 worldToEnvironment{1.0f};
};
static_assert(sizeof(SceneData) == 1504 && offsetof(SceneData, cameraPosition) == 64 &&
              offsetof(SceneData, lighting) == 80 &&
              offsetof(SceneData, directionalViewProjections) == 96 &&
              offsetof(SceneData, cameraDepth) == 352 && offsetof(SceneData, cascadeEnds) == 368 &&
              offsetof(SceneData, cascadeBias) == 384 && offsetof(SceneData, cascadeTexelSize) == 400 &&
              offsetof(SceneData, shadowParams) == 416 && offsetof(SceneData, lights) == 432 &&
              offsetof(SceneData, localShadowParams) == 944 &&
              offsetof(SceneData, localShadowProjection) == 960 &&
              offsetof(SceneData, pointViewProjections) == 976 &&
              offsetof(SceneData, spotViewProjection) == 1360 &&
              offsetof(SceneData, renderOptions) == 1424 &&
              offsetof(SceneData, worldToEnvironment) == 1440);

// A caster can reach the slice if a ray from it along the light direction enters the frustum.
// Use inward-facing planes, so a point is inside when every plane distance is non-negative.
std::vector<glm::vec4> casterPlanes(const glm::mat4& viewProjection, float nearDepth,
                                    float farDepth, glm::vec3 direction, float padding)
{
    const auto rows = glm::transpose(viewProjection);
    const glm::vec4 w(0, 0, 0, 1);
    // In our perspective projection clip W is positive view depth.
    const std::array planes{rows[3] + rows[0], rows[3] - rows[0],       rows[3] + rows[1],
                            rows[3] - rows[1], rows[3] - nearDepth * w, farDepth * w - rows[3]};
    std::vector<glm::vec4> result;
    result.reserve(12);
    const auto add = [&](glm::vec4 plane)
    {
        const float length = glm::length(glm::vec3(plane));
        if (length > 1e-5f) // Skip degenerate edges parallel to the light.
            result.push_back(plane / length + padding * w);
    };
    for (const auto& exit : planes)
    {
        const float a = glm::dot(glm::vec3(exit), direction);
        if (a > 0.0f)
            continue;
        // A ray already outside an exit plane cannot get back inside.
        add(exit);
        for (const auto& entry : planes)
        {
            const float b = glm::dot(glm::vec3(entry), direction);
            // Entry must precede exit. Combining the two planes cancels the ray distance
            // and gives a silhouette plane parallel to the light.
            if (b > 0.0f)
                add(b * exit - a * entry);
        }
    }
    return result;
}

auto fitDirectionalCascades(SceneData& scene, const glm::mat4& view, const glm::mat4& projection,
                            float nearPlane, glm::vec3 sceneCenter, glm::vec3 extent,
                            const RenderSettings& settings, int lightIndex)
{
    std::array<std::vector<glm::vec4>, RenderSettings::maxShadowCascades> planes;
    const int count = std::clamp(settings.shadowCascades, 1, RenderSettings::maxShadowCascades);
    scene.renderOptions.z = static_cast<uint32_t>(count);
    scene.cameraDepth = -glm::transpose(view)[2];

    // Project the scene box onto the view axis, skipping empty space in front of distant models.
    const float depth = glm::dot(scene.cameraDepth, glm::vec4(sceneCenter, 1.0f));
    const float halfRange = glm::dot(glm::abs(glm::vec3(scene.cameraDepth)), extent);
    const float sceneFar = depth + halfRange;
    const float limit = settings.shadowDistance > 0.0f ? settings.shadowDistance : sceneFar;
    const float shadowFar = std::max(nearPlane + 0.001f, std::min(sceneFar, limit));
    const float shadowNear = std::max(nearPlane, std::min(depth - halfRange, shadowFar - 0.001f));
    if (limit < sceneFar)
        scene.shadowParams.w = shadowFar;

    const glm::vec3 direction(scene.lights[lightIndex].directionType);
    const glm::vec3 up = std::abs(direction.y) > 0.99f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);
    const glm::mat4 lightView = glm::lookAt(glm::vec3(0.0f), direction, up);
    const glm::mat4 lightFromCamera = lightView * glm::inverse(view);
    const float casterNearZ =
        -glm::dot(direction, sceneCenter) + glm::dot(glm::abs(direction), extent);
    const glm::vec2 frustumSlope = 1.0f / glm::vec2(projection[0][0], projection[1][1]);
    // Allow for receiver normal bias, diagonal PCF taps and the texel footprint.
    const float margin =
        std::sqrt(2.0f) * (std::abs(scene.shadowParams.y) + std::abs(scene.shadowParams.z) + 1.0f);

    float sliceNear = shadowNear;
    for (int i = 0; i < count; ++i)
    {
        const float fraction = float(i + 1) / float(count);
        const float logarithmic = shadowNear * std::pow(shadowFar / shadowNear, fraction);
        const float linear = std::lerp(shadowNear, shadowFar, fraction);
        const float sliceFar =
            i + 1 == count ? shadowFar : std::lerp(linear, logarithmic, settings.shadowSplitLambda);
        const float halfDepth = (sliceFar - sliceNear) * 0.5f;
        const glm::vec3 center(lightFromCamera * glm::vec4(0, 0, -(sliceNear + halfDepth), 1));
        // Enclose the slice in a sphere so turning the camera doesn't change the XY scale.
        const glm::vec2 farCorner = frustumSlope * sliceFar;
        const float radius = std::sqrt(glm::dot(farCorner, farCorner) + halfDepth * halfDepth);
        // Leave a margin for snapping the center and sampling around the receiver.
        const float mapRadius = radius * float(shadowExtent.width) / float(shadowExtent.width - 16);
        const float texelSize = 2.0f * mapRadius / float(shadowExtent.width);
        const glm::vec2 snapped = glm::round(glm::vec2(center) / texelSize) * texelSize;

        // Keep casters toward the light even if they're outside this camera slice.
        const float nearZ = std::max(casterNearZ, center.z + radius);
        const float farZ = center.z - radius;
        auto lightProjection = glm::ortho(snapped.x - mapRadius, snapped.x + mapRadius,
                                          snapped.y - mapRadius, snapped.y + mapRadius, -nearZ, -farZ);
        lightProjection[1][1] *= -1.0f;
        lightProjection[3][1] *= -1.0f;
        scene.directionalViewProjections[i] = lightProjection * lightView;
        scene.cascadeEnds[i] = sliceFar;
        scene.cascadeBias[i] = settings.shadowBias * std::abs(lightProjection[2][2]);
        scene.cascadeTexelSize[i] = texelSize;
        planes[i] = casterPlanes(scene.viewProjection, sliceNear, sliceFar, direction,
                                 margin * texelSize + std::abs(settings.shadowBias));
        sliceNear = sliceFar;
    }
    return planes;
}

bool outsideFrustum(const ModelBounds& bounds, const glm::mat4& worldFromLocal,
                    const glm::mat4& clipFromWorld, std::span<const glm::vec4> casterPlanes)
{
    const auto rows = glm::transpose(clipFromWorld * worldFromLocal);
    const std::array planes{rows[3] + rows[0], rows[3] - rows[0], rows[3] + rows[1],
                            rows[3] - rows[1], rows[2],           rows[3] - rows[2]};
    const glm::vec3 center = (bounds.minimum + bounds.maximum) * 0.5f;
    const glm::vec3 halfSize = (bounds.maximum - bounds.minimum) * 0.5f;
    const auto outside = [&](const glm::vec4& plane)
    {
        const float distance = glm::dot(plane, glm::vec4(center, 1.0f));
        const float radius = glm::dot(glm::abs(glm::vec3(plane)), halfSize);
        return distance + radius < -1e-5f * (std::abs(distance) + radius + 1.0f);
    };
    if (std::ranges::any_of(planes, outside))
        return true;
    // Transform the extra world-space planes into the same local space as the mesh bounds.
    for (const auto& plane : casterPlanes)
        if (outside(glm::transpose(worldFromLocal) * plane))
            return true;
    return false;
}

void check(VkResult result, const char* operation)
{
    if (result != VK_SUCCESS)
        throw std::runtime_error(std::string(operation) + ": VkResult " + std::to_string(result));
}

VkShaderModule loadShader(VkDevice device, const char* filename)
{
    const auto path = std::filesystem::path(KOSMOS_SHADER_DIR) / filename;
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file)
        throw std::runtime_error("Cannot open shader: " + path.string());
    const auto size = file.tellg();
    if (size <= 0 || size % sizeof(uint32_t) != 0)
        throw std::runtime_error("Invalid SPIR-V size: " + path.string());
    std::vector<uint32_t> code(static_cast<size_t>(size) / sizeof(uint32_t));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(code.data()), static_cast<std::streamsize>(size)))
        throw std::runtime_error("Cannot read shader: " + path.string());
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = static_cast<size_t>(size);
    info.pCode = code.data();
    VkShaderModule shader{};
    check(vkCreateShaderModule(device, &info, nullptr, &shader), "Create shader module");
    return shader;
}

VkPipeline createComputePipeline(VkDevice device, VkPipelineLayout layout, const char* filename)
{
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.module = loadShader(device, filename);
    info.stage.pName = "computeMain";
    info.layout = layout;
    VkPipeline pipeline{};
    const auto result = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
    vkDestroyShaderModule(device, info.stage.module, nullptr);
    check(result, "Create compute pipeline");
    return pipeline;
}

#ifndef NDEBUG
VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT,
                                             VkDebugUtilsMessageTypeFlagsEXT,
                                             const VkDebugUtilsMessengerCallbackDataEXT* data,
                                             void*)
{
    std::cerr << "[Vulkan] " << data->pMessage << '\n';
    return VK_FALSE;
}
#endif
} // namespace

VulkanRenderer::VulkanRenderer(GLFWwindow* window) : window_(window)
{
    try
    {
        createInstance();
        check(glfwCreateWindowSurface(instance_, window_, nullptr, &surface_), "Create surface");
        createDevice();

        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pool.queueFamilyIndex = graphicsFamily_;
        check(vkCreateCommandPool(device_, &pool, nullptr, &commandPool_), "Create command pool");
        VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool = commandPool_;
        allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = 1;
        check(vkAllocateCommandBuffers(device_, &allocate, &commandBuffer_),
              "Allocate command buffer");

        createEnvironment();
        // Stop at 16x8: even rough reflections retain directional lighting.
        prefilteredEnvironment_ = precomputeEnvironment("prefilter.compute.spv", {256, 128}, 5);
        prefilteredSheen_ = precomputeEnvironment("prefilter.compute.spv", {128, 64}, 5, true);
        brdfLut_ = precomputeEnvironment("brdf_lut.compute.spv", {256, 256});
        destroyImage(environment_); // Only the filtered lighting maps are needed for drawing.
        createShadowResources();
        createDescriptors();
        updateColorLut();

        VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        check(vkCreateSemaphore(device_, &semaphore, nullptr, &acquired_),
              "Create acquire semaphore");
        VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        check(vkCreateFence(device_, &fence, nullptr, &frameFence_), "Create frame fence");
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
            static_cast<VulkanRenderer*>(glfwGetWindowUserPointer(window))->resized_ = true;
        });
}

VulkanRenderer::~VulkanRenderer()
{
    glfwSetFramebufferSizeCallback(window_, nullptr);
    glfwSetWindowUserPointer(window_, nullptr);
    destroy();
}

OverlayTarget VulkanRenderer::overlayTarget() const
{
    return {instance_,
            physicalDevice_,
            device_,
            graphicsFamily_,
            graphicsQueue_,
            format_,
            static_cast<uint32_t>(images_.size())};
}

VulkanRenderer::UploadCommands::~UploadCommands()
{
    vkDestroyFence(device, fence, nullptr);
    vkDestroyCommandPool(device, pool, nullptr);
}

ModelHandle VulkanRenderer::uploadModel(Model&& model, const ImportProgress& progress)
{
    if (progress)
        progress(ImportStage::UploadingGeometry);
    UploadCommands upload{device_};
    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.flags =
        VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool.queueFamilyIndex = graphicsFamily_;
    check(vkCreateCommandPool(device_, &pool, nullptr, &upload.pool), "Create model upload pool");
    VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocate.commandPool = upload.pool;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = 1;
    check(vkAllocateCommandBuffers(device_, &allocate, &upload.command),
          "Allocate model upload commands");
    const VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    check(vkCreateFence(device_, &fence, nullptr, &upload.fence), "Create model upload fence");

    ModelResources replacement;
    replacement.materials = std::move(model.materials);
    replacement.draws = std::move(model.draws);
    try
    {
        const size_t morphBytes = model.morphDeltas.size() * sizeof(MorphDelta);
        const size_t uvBytes = model.advancedUvs.size() * sizeof(glm::vec4);
        static_assert(sizeof(glm::mat4) == 4 * sizeof(glm::vec4));
        constexpr size_t matrixSize = sizeof(glm::mat4);
        const size_t instanceBytes = model.instanceTransforms.size() * matrixSize;
        const size_t geometryBytes = morphBytes + uvBytes;
        const size_t instanceOffset = (geometryBytes + matrixSize - 1) / matrixSize * matrixSize;
        const size_t bytes = instanceBytes ? instanceOffset + instanceBytes : geometryBytes;
        if (bytes != 0)
        {
            VkPhysicalDeviceProperties properties;
            vkGetPhysicalDeviceProperties(physicalDevice_, &properties);
            if (bytes > properties.limits.maxStorageBufferRange)
                throw std::runtime_error("Geometry data exceeds the device storage buffer limit");
            if (uvBytes || instanceBytes)
            {
                std::vector<std::byte> payload(bytes);
                if (morphBytes)
                    std::memcpy(payload.data(), model.morphDeltas.data(), morphBytes);
                if (uvBytes)
                {
                    std::memcpy(payload.data() + morphBytes, model.advancedUvs.data(), uvBytes);
                    for (auto& vertex : model.vertices)
                        if (vertex.advancedUv)
                            vertex.advancedUv += static_cast<uint32_t>(morphBytes / sizeof(glm::vec4));
                }
                if (instanceBytes)
                {
                    std::memcpy(payload.data() + instanceOffset, model.instanceTransforms.data(),
                                instanceBytes);
                    for (auto& draw : replacement.draws)
                        if (draw.firstInstance)
                            draw.firstInstance += static_cast<uint32_t>(instanceOffset / matrixSize);
                }
                replacement.geometryData =
                    uploadBuffer(payload.data(), bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, upload);
            }
            else
                replacement.geometryData = uploadBuffer(model.morphDeltas.data(), bytes,
                                                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, upload);
        }
        replacement.vertices =
            uploadBuffer(model.vertices.data(), model.vertices.size() * sizeof(Vertex),
                         VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, upload);
        if (progress)
            progress(ImportStage::UploadingGeometry);
        replacement.indices =
            uploadBuffer(model.indices.data(), model.indices.size() * sizeof(uint32_t),
                         VK_BUFFER_USAGE_INDEX_BUFFER_BIT, upload);
        replacement.textures.resize(model.textures.size());
        for (size_t i = 0; i < model.textures.size(); ++i)
        {
            if (progress)
                progress(ImportStage::UploadingTextures);
            replacement.textures[i] = createTexture(model.textures[i], upload);
        }
        if (model.environment)
        {
            if (progress)
                progress(ImportStage::UploadingTextures);
            VkPhysicalDeviceProperties properties;
            vkGetPhysicalDeviceProperties(physicalDevice_, &properties);
            const auto environment =
                decodeEnvironment(*model.environment, properties.limits.maxImageDimension2D);
            constexpr auto format = VK_FORMAT_R32G32B32A32_SFLOAT;
            replacement.environment =
                uploadImage(environment.radiance.data(), {environment.width, environment.height},
                            format, environment.radiance.size() * sizeof(glm::vec4),
                            static_cast<uint32_t>(environment.mipOffsets.size()), upload.command,
                            upload.fence, environment.mipOffsets);
            replacement.irradiance =
                createIrradianceBuffer(IrradianceSH::fromGltf(*model.environment));
        }
        if (progress)
            progress(ImportStage::Finalizing);
        createModelDescriptors(replacement);
        if (progress)
            progress(ImportStage::Finalizing);
        std::lock_guard lock(modelsMutex_);
        const ModelHandle handle{models_.size(), model.bounds, model.center, model.radius,
                                 std::make_shared<ModelScene>(std::move(model.scene))};
        models_.push_back(std::move(replacement));
        return handle;
    }
    catch (...)
    {
        destroyModel(replacement);
        throw;
    }
}

void VulkanRenderer::destroyModel(ModelResources& model)
{
    vkDestroyDescriptorPool(device_, model.pool, nullptr);
    destroyImage(model.environment);
    destroyBuffer(model.irradiance);
    for (const auto& entry : model.samplers)
        vkDestroySampler(device_, entry.second, nullptr);
    for (auto& texture : model.textures)
        destroyImage(texture);
    destroyBuffer(model.indices);
    destroyBuffer(model.vertices);
    destroyBuffer(model.geometryData);
}

void VulkanRenderer::createInstance()
{
    uint32_t count = 0;
    const char** required = glfwGetRequiredInstanceExtensions(&count);
    if (!required)
        throw std::runtime_error("GLFW cannot find Vulkan surface extensions");
    std::vector<const char*> extensions(required, required + count);
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "KosmosEngine";
    app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo = &app;

#ifndef NDEBUG
    const char* layer = "VK_LAYER_KHRONOS_validation";
    uint32_t layerCount = 0;
    check(vkEnumerateInstanceLayerProperties(&layerCount, nullptr), "Enumerate instance layers");
    std::vector<VkLayerProperties> layers(layerCount);
    check(vkEnumerateInstanceLayerProperties(&layerCount, layers.data()),
          "Enumerate instance layers");
    if (std::ranges::none_of(layers,
                             [layer](const auto& p)
                             {
                                 return std::strcmp(p.layerName, layer) == 0;
                             }))
        throw std::runtime_error("Install the Vulkan SDK validation layer for Debug builds");
    extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    VkDebugUtilsMessengerCreateInfoEXT debug{
        VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
    debug.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                            VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    debug.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                        VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                        VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    debug.pfnUserCallback = debugCallback;
    info.enabledLayerCount = 1;
    info.ppEnabledLayerNames = &layer;
    info.pNext = &debug;
#endif
    info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    info.ppEnabledExtensionNames = extensions.data();
    check(vkCreateInstance(&info, nullptr, &instance_), "Create Vulkan 1.3 instance");
#ifndef NDEBUG
    auto createMessenger = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
        vkGetInstanceProcAddr(instance_, "vkCreateDebugUtilsMessengerEXT"));
    if (!createMessenger)
        throw std::runtime_error("Debug utils extension is unavailable");
    check(createMessenger(instance_, &debug, nullptr, &messenger_), "Create debug messenger");
#endif
}

void VulkanRenderer::createDevice()
{
    uint32_t timestampBits = 0;
    float timestampPeriod = 0;
    uint32_t count = 0;
    check(vkEnumeratePhysicalDevices(instance_, &count, nullptr), "Enumerate GPUs");
    std::vector<VkPhysicalDevice> devices(count);
    check(vkEnumeratePhysicalDevices(instance_, &count, devices.data()), "Enumerate GPUs");
    for (auto candidate : devices)
    {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(candidate, &properties);
        VkPhysicalDeviceVulkan13Features features13{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        features.pNext = &features13;
        vkGetPhysicalDeviceFeatures2(candidate, &features);
        if (properties.apiVersion < VK_API_VERSION_1_3 ||
            properties.limits.maxPerStageDescriptorSamplers < materialSamplerCount + 2 ||
            properties.limits.maxPerStageDescriptorSampledImages < materialSamplerCount + 2 ||
            properties.limits.maxVertexOutputComponents < 76 ||
            properties.limits.maxFragmentInputComponents < 76 || !features13.dynamicRendering ||
            !features13.synchronization2 || !features13.shaderDemoteToHelperInvocation)
            continue;

        uint32_t extensionCount = 0;
        check(vkEnumerateDeviceExtensionProperties(candidate, nullptr, &extensionCount, nullptr),
              "Enumerate device extensions");
        std::vector<VkExtensionProperties> extensions(extensionCount);
        check(vkEnumerateDeviceExtensionProperties(candidate, nullptr, &extensionCount,
                                                   extensions.data()),
              "Enumerate device extensions");
        if (std::ranges::none_of(extensions,
                                 [](const auto& p)
                                 {
                                     return std::strcmp(p.extensionName,
                                                        VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0;
                                 }))
            continue;

        uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, families.data());
        uint32_t graphics = UINT32_MAX, present = UINT32_MAX;
        for (uint32_t i = 0; i < familyCount; ++i)
        {
            VkBool32 supported = VK_FALSE;
            check(vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface_, &supported),
                  "Query presentation support");
            constexpr VkQueueFlags required = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
            const bool graphicsCompute = (families[i].queueFlags & required) == required;
            if (graphicsCompute)
                graphics = i;
            if (supported)
                present = i;
            if (graphicsCompute && supported)
            {
                graphics = present = i;
                break;
            }
        }
        uint32_t formatCount = 0, modeCount = 0;
        check(vkGetPhysicalDeviceSurfaceFormatsKHR(candidate, surface_, &formatCount, nullptr),
              "Query surface formats");
        check(vkGetPhysicalDeviceSurfacePresentModesKHR(candidate, surface_, &modeCount, nullptr),
              "Query present modes");
        if (graphics == UINT32_MAX || present == UINT32_MAX || !formatCount || !modeCount)
            continue;
        physicalDevice_ = candidate;
        timestampBits = families[graphics].timestampValidBits;
        timestampPeriod = properties.limits.timestampPeriod;
        bcTextures_ = features.features.textureCompressionBC != VK_FALSE;
        graphicsFamily_ = graphics;
        presentFamily_ = present;
        std::cout << "Vulkan GPU: " << properties.deviceName << std::endl;
        break;
    }
    if (!physicalDevice_)
        throw std::runtime_error("No GPU supports Vulkan 1.3, graphics/compute, dynamic rendering, "
                                 "synchronization2, presentation and the PBR shader limits");

    const float priority = 1.0f;
    const std::array families{graphicsFamily_, presentFamily_};
    std::vector<VkDeviceQueueCreateInfo> queues;
    for (uint32_t family : families)
    {
        if (!queues.empty() && family == queues.front().queueFamilyIndex)
            continue;
        VkDeviceQueueCreateInfo queue{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queue.queueFamilyIndex = family;
        queue.queueCount = 1;
        queue.pQueuePriorities = &priority;
        queues.push_back(queue);
    }
    VkPhysicalDeviceVulkan13Features features{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features.dynamicRendering = VK_TRUE;
    features.synchronization2 = VK_TRUE;
    features.shaderDemoteToHelperInvocation = VK_TRUE; // Slang discard keeps helper derivatives.
    VkPhysicalDeviceFeatures enabled{};
    enabled.textureCompressionBC = bcTextures_;
    const char* extension = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    info.pNext = &features;
    info.pEnabledFeatures = &enabled;
    info.queueCreateInfoCount = static_cast<uint32_t>(queues.size());
    info.pQueueCreateInfos = queues.data();
    info.enabledExtensionCount = 1;
    info.ppEnabledExtensionNames = &extension;
    check(vkCreateDevice(physicalDevice_, &info, nullptr, &device_), "Create logical device");
    vkGetDeviceQueue(device_, graphicsFamily_, 0, &graphicsQueue_);
    vkGetDeviceQueue(device_, presentFamily_, 0, &presentQueue_);
    profiler_.initialize(device_, timestampBits, timestampPeriod);
}

uint32_t VulkanRenderer::findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags properties)
{
    VkPhysicalDeviceMemoryProperties memory;
    vkGetPhysicalDeviceMemoryProperties(physicalDevice_, &memory);
    for (uint32_t i = 0; i < memory.memoryTypeCount; ++i)
        if ((typeBits & (1u << i)) &&
            (memory.memoryTypes[i].propertyFlags & properties) == properties)
            return i;
    throw std::runtime_error("No compatible memory type");
}

VulkanRenderer::Buffer VulkanRenderer::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage,
                                                    VkMemoryPropertyFlags properties)
{
    Buffer buffer;
    try
    {
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = size;
        info.usage = usage;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        check(vkCreateBuffer(device_, &info, nullptr, &buffer.handle), "Create buffer");
        VkMemoryRequirements requirements;
        vkGetBufferMemoryRequirements(device_, buffer.handle, &requirements);
        VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocate.allocationSize = requirements.size;
        allocate.memoryTypeIndex = findMemoryType(requirements.memoryTypeBits, properties);
        check(vkAllocateMemory(device_, &allocate, nullptr, &buffer.memory),
              "Allocate buffer memory");
        check(vkBindBufferMemory(device_, buffer.handle, buffer.memory, 0), "Bind buffer memory");
    }
    catch (...)
    {
        destroyBuffer(buffer);
        throw;
    }
    return buffer;
}

VulkanRenderer::Buffer VulkanRenderer::uploadBuffer(const void* data, VkDeviceSize size,
                                                    VkBufferUsageFlags usage,
                                                    const UploadCommands& upload)
{
    Buffer staging;
    Buffer destination;
    try
    {
        staging = createBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                               VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                   VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        void* mapped = nullptr;
        check(vkMapMemory(device_, staging.memory, 0, size, 0, &mapped), "Map staging memory");
        std::memcpy(mapped, data, static_cast<size_t>(size));
        vkUnmapMemory(device_, staging.memory);
        destination = createBuffer(size, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

        beginUpload(upload.command);
        const VkBufferCopy region{0, 0, size};
        vkCmdCopyBuffer(upload.command, staging.handle, destination.handle, 1, &region);
        VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        if (usage & VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)
        {
            barrier.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT;
            barrier.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
        }
        else
        {
            barrier.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;
            barrier.dstAccessMask =
                VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT;
        }
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependency.memoryBarrierCount = 1;
        dependency.pMemoryBarriers = &barrier;
        vkCmdPipelineBarrier2(upload.command, &dependency);
        endUpload(upload.command, upload.fence);
    }
    catch (...)
    {
        destroyBuffer(staging);
        destroyBuffer(destination);
        throw;
    }
    destroyBuffer(staging);
    return destination;
}

void VulkanRenderer::destroyBuffer(Buffer& buffer)
{
    vkDestroyBuffer(device_, buffer.handle, nullptr);
    vkFreeMemory(device_, buffer.memory, nullptr);
    buffer = {};
}

void VulkanRenderer::beginUpload(VkCommandBuffer command)
{
    check(vkResetCommandBuffer(command, 0), "Reset upload command buffer");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(command, &begin), "Begin upload");
}

void VulkanRenderer::endUpload(VkCommandBuffer commands, VkFence fence)
{
    check(vkEndCommandBuffer(commands), "End upload");
    VkCommandBufferSubmitInfo command{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    command.commandBuffer = commands;
    VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &command;
    if (fence)
        check(vkResetFences(device_, 1, &fence), "Reset upload fence");
    {
        auto lock = lockQueues();
        check(vkQueueSubmit2(graphicsQueue_, 1, &submit, fence), "Submit upload");
        if (!fence)
            check(vkQueueWaitIdle(graphicsQueue_), "Wait for startup upload");
    }
    if (fence)
        check(vkWaitForFences(device_, 1, &fence, VK_TRUE, UINT64_MAX), "Wait for upload fence");
}

VulkanRenderer::Image VulkanRenderer::createImage(VkExtent2D extent, VkFormat format,
                                                  VkImageUsageFlags usage,
                                                  VkImageAspectFlags aspect, uint32_t mipLevels,
                                                  VkSampleCountFlagBits samples, uint32_t layers,
                                                  bool cube, uint32_t depth)
{
    Image image;
    image.format = format;
    try
    {
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.flags = cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
        info.imageType = depth > 1 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
        info.format = format;
        info.extent = {extent.width, extent.height, depth};
        info.mipLevels = mipLevels;
        info.arrayLayers = layers;
        info.samples = samples;
        info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = usage;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        check(vkCreateImage(device_, &info, nullptr, &image.handle), "Create image");
        VkMemoryRequirements requirements;
        vkGetImageMemoryRequirements(device_, image.handle, &requirements);
        VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocate.allocationSize = requirements.size;
        allocate.memoryTypeIndex =
            findMemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        check(vkAllocateMemory(device_, &allocate, nullptr, &image.memory),
              "Allocate image memory");
        check(vkBindImageMemory(device_, image.handle, image.memory, 0), "Bind image memory");
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = image.handle;
        view.viewType = depth > 1    ? VK_IMAGE_VIEW_TYPE_3D
                        : cube       ? VK_IMAGE_VIEW_TYPE_CUBE
                        : layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY
                                     : VK_IMAGE_VIEW_TYPE_2D;
        view.format = format;
        view.subresourceRange = {aspect, 0, mipLevels, 0, info.arrayLayers};
        check(vkCreateImageView(device_, &view, nullptr, &image.view), "Create image view");
    }
    catch (...)
    {
        destroyImage(image);
        throw;
    }
    return image;
}

void VulkanRenderer::destroyImage(Image& image)
{
    vkDestroyImageView(device_, image.view, nullptr);
    vkDestroyImage(device_, image.handle, nullptr);
    vkFreeMemory(device_, image.memory, nullptr);
    image = {};
}

VulkanRenderer::Image VulkanRenderer::createTexture(const TextureSource& source,
                                                    const UploadCommands& upload)
{
    VkFormat format = source.srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    if (!source.hasImage())
    {
        const auto fallback = source.flatNormal ? std::array<uint8_t, 4>{128, 128, 255, 255}
                                                : std::array<uint8_t, 4>{255, 255, 255, 255};
        return uploadImage(fallback.data(), {1, 1}, format, fallback.size(), 1, upload.command,
                           upload.fence);
    }
    if (source.encoding == TextureEncoding::Dds && !bcTextures_)
        throw std::runtime_error("DDS textures require Vulkan BC texture support");
    VkPhysicalDeviceProperties deviceProperties;
    vkGetPhysicalDeviceProperties(physicalDevice_, &deviceProperties);
    const auto texture = decodeTexture(source, deviceProperties.limits.maxImageDimension2D);
    const VkExtent2D extent{texture.width, texture.height};
    switch (texture.format)
    {
    case TextureFormat::Bc1:
        format = source.srgb ? VK_FORMAT_BC1_RGBA_SRGB_BLOCK : VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
        break;
    case TextureFormat::Bc3:
        format = source.srgb ? VK_FORMAT_BC3_SRGB_BLOCK : VK_FORMAT_BC3_UNORM_BLOCK;
        break;
    case TextureFormat::Bc5:
        format = VK_FORMAT_BC5_UNORM_BLOCK;
        break;
    case TextureFormat::Rgba8:
        break;
    }
    const uint32_t mipLevels = texture.format == TextureFormat::Rgba8
        ? std::bit_width(std::max(extent.width, extent.height))
        : static_cast<uint32_t>(texture.mipOffsets.size());
    auto image = uploadImage(texture.data.get(), extent, format, texture.bytes, mipLevels,
                             upload.command, upload.fence, texture.mipOffsets);
    std::cout << "Texture: " << extent.width << 'x' << extent.height << ", " << mipLevels
              << " mip levels\n";
    return image;
}

VulkanRenderer::Image VulkanRenderer::uploadImage(const void* pixels, VkExtent2D extent,
                                                  VkFormat format, VkDeviceSize bytes,
                                                  uint32_t mipLevels, VkCommandBuffer command,
                                                  VkFence fence, std::span<const size_t> mipOffsets,
                                                  uint32_t depth)
{
    VkPhysicalDeviceProperties deviceProperties;
    vkGetPhysicalDeviceProperties(physicalDevice_, &deviceProperties);
    const auto& limits = deviceProperties.limits;
    const auto limit = depth > 1 ? limits.maxImageDimension3D : limits.maxImageDimension2D;
    if (!extent.width || !extent.height || !depth ||
        std::max({extent.width, extent.height, depth}) > limit)
        throw std::runtime_error("Texture dimensions exceed device limits");
    if (depth > 1 && mipLevels != 1)
        throw std::runtime_error("3D textures require a single mip level");
    VkFormatProperties properties;
    vkGetPhysicalDeviceFormatProperties(physicalDevice_, format, &properties);
    VkFormatFeatureFlags required = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                    VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                                    VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    const uint32_t copiedLevels = std::max(1u, static_cast<uint32_t>(mipOffsets.size()));
    const bool needsBlits = copiedLevels < mipLevels;
    if (needsBlits)
        required |= VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT |
                    VK_FORMAT_FEATURE_BLIT_DST_BIT;
    if ((properties.optimalTilingFeatures & required) != required)
        throw std::runtime_error("Texture format lacks required Vulkan features");

    Buffer staging;
    Image image;
    try
    {
        staging = createBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                               VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                   VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        void* mapped = nullptr;
        check(vkMapMemory(device_, staging.memory, 0, bytes, 0, &mapped),
              "Map texture staging memory");
        std::memcpy(mapped, pixels, static_cast<size_t>(bytes));
        vkUnmapMemory(device_, staging.memory);
        const VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                        VK_IMAGE_USAGE_SAMPLED_BIT |
                                        (needsBlits ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0);
        image = createImage(extent, format, usage, VK_IMAGE_ASPECT_COLOR_BIT, mipLevels,
                            VK_SAMPLE_COUNT_1_BIT, 1, false, depth);
        beginUpload(command);
        VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image.handle;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mipLevels, 0, 1};
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependency.imageMemoryBarrierCount = 1;
        dependency.pImageMemoryBarriers = &barrier;
        vkCmdPipelineBarrier2(command, &dependency);
        std::vector<VkBufferImageCopy> copies(copiedLevels);
        for (uint32_t level = 0; level < copiedLevels; ++level)
        {
            auto& copy = copies[level];
            copy.bufferOffset = mipOffsets.empty() ? 0 : mipOffsets[level];
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
            copy.imageExtent = {std::max(extent.width >> level, 1u),
                                std::max(extent.height >> level, 1u), depth};
        }
        vkCmdCopyBufferToImage(command, staging.handle, image.handle,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, copiedLevels, copies.data());
        generateMipmaps(image, extent, copiedLevels, mipLevels, command);
        endUpload(command, fence);
    }
    catch (...)
    {
        destroyBuffer(staging);
        destroyImage(image);
        throw;
    }
    destroyBuffer(staging);
    return image;
}

namespace
{
std::vector<float> makeStudioPanorama(VkExtent2D extent)
{
    std::vector<float> pixels;
    pixels.reserve(size_t(extent.width) * extent.height * 4);
    constexpr float tau = 2.0f * std::numbers::pi_v<float>;
    constexpr glm::vec3 ceiling(0.025f, 0.037f, 0.063f);
    constexpr glm::vec3 floor(0.012f, 0.017f, 0.03f);
    constexpr glm::vec3 backdrop(0.105f, 0.135f, 0.19f);
    for (uint32_t y = 0; y < extent.height; ++y)
    {
        const float v = (float(y) + 0.5f) / float(extent.height);
        const float horizon = glm::smoothstep(0.0f, 0.5f, std::min(v, 1.0f - v));
        const auto base = glm::mix(v < 0.5f ? ceiling : floor, backdrop, horizon * horizon);
        const float horizonGlow = std::exp(-340.0f * (v - 0.5f) * (v - 0.5f));
        const float panelHeight = 1.0f - glm::smoothstep(0.085f, 0.105f, std::abs(v - 0.43f));
        const float floorGlow = glm::smoothstep(0.50f, 0.63f, v) *
                                (1.0f - glm::smoothstep(0.66f, 0.94f, v));
        for (uint32_t x = 0; x < extent.width; ++x)
        {
            const float u = (float(x) + 0.5f) / float(extent.width);
            const float key = std::cos(tau * (u - 0.08f));
            const float fill = std::cos(tau * (u - 0.30f));
            const float softbox = glm::smoothstep(0.89f, 0.94f, key) * panelHeight;
            const float fillLight = glm::smoothstep(0.67f, 0.94f, fill) * panelHeight;
            const auto spill = glm::mix(glm::vec3(0.05f, 0.11f, 0.21f),
                                        glm::vec3(0.26f, 0.12f, 0.048f), key * 0.5f + 0.5f);
            const auto floorLight = glm::smoothstep(0.60f, 1.0f, key) * glm::vec3(0.24f, 0.07f, 0.024f) +
                                    glm::smoothstep(0.60f, 1.0f, fill) * glm::vec3(0.018f, 0.10f, 0.28f);
            const auto light = base + horizonGlow * spill + floorGlow * floorLight +
                               softbox * glm::vec3(3.0f, 2.35f, 1.68f) +
                               fillLight * glm::vec3(0.54f, 0.80f, 1.28f);
            pixels.insert(pixels.end(), {light.r, light.g, light.b, 1.0f});
        }
    }
    return pixels;
}
} // namespace

VulkanRenderer::Buffer VulkanRenderer::createIrradianceBuffer(const IrradianceSH& sh)
{
    auto buffer =
        createBuffer(sizeof(sh), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    void* mapped = nullptr;
    const auto result = vkMapMemory(device_, buffer.memory, 0, sizeof(sh), 0, &mapped);
    if (result != VK_SUCCESS)
    {
        destroyBuffer(buffer);
        check(result, "Map irradiance coefficients");
    }
    std::memcpy(mapped, &sh, sizeof(sh));
    vkUnmapMemory(device_, buffer.memory);
    return buffer;
}

void VulkanRenderer::createEnvironment()
{
    const std::filesystem::path path(u8"" KOSMOS_ENVIRONMENT_PATH);
    const auto load = [&](const float* rgba, VkExtent2D extent)
    {
        constexpr VkFormat format = VK_FORMAT_R32G32B32A32_SFLOAT;
        const VkDeviceSize bytes = VkDeviceSize(extent.width) * extent.height * 4 * sizeof(float);
        const auto sh = IrradianceSH::project(rgba, extent.width, extent.height);
        environment_ = uploadImage(rgba, extent, format, bytes, std::bit_width(extent.width),
                                   commandBuffer_);
        return sh;
    };
    IrradianceSH sh;
    bool loadedPanorama = false;
    try
    {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(physicalDevice_, &properties);
        const auto panorama = decodeHdrPanorama(path, properties.limits.maxImageDimension2D);
        sh = load(panorama.pixels.get(), {panorama.width, panorama.height});
        loadedPanorama = true;
        std::clog << "Loaded HDR environment " << pathUtf8(path) << " (" << panorama.width << 'x'
                  << panorama.height << ")\n";
    }
    catch (const std::exception& error)
    {
        std::cerr << "Cannot load " << pathUtf8(path) << " (" << error.what()
                  << "). Using the procedural studio environment.\n";
        constexpr VkExtent2D extent{512, 256};
        const auto pixels = makeStudioPanorama(extent);
        sh = load(pixels.data(), extent);
    }

    irradiance_ = createIrradianceBuffer(sh);
    // Daylight defaults for the bundled HDR. Keep the procedural studio neutral.
    if (loadedPanorama)
    {
        defaultSettings_.environmentIntensity = 3750.0f;
        defaultSettings_.whiteBalance.temperature = -0.7f;
    }

    // Like Filament Viewer, initialize the sun once. The editor can then adjust it independently.
    if (const auto sun = sh.estimateSun())
    {
        defaultSettings_.sunDirection = sun->direction;
        defaultSettings_.sunColor = sun->color;
        // Calibrate direct light against the sky for this HDR. The gain only
        // affects the initial sun intensity, never the diffuse or specular IBL.
        const float sunScale = loadedPanorama ? 4.8f : 1.0f;
        defaultSettings_.sunIntensity = sun->intensity * defaultSettings_.environmentIntensity * sunScale;

        // Rotate the panorama and sun together. Adjust only the sun's elevation
        // to set the shadow length without tilting the horizon.
        const float horizontal = glm::length(glm::vec2(sun->direction.x, sun->direction.z));
        if (loadedPanorama && horizontal > 1e-5f)
        {
            defaultSettings_.environmentRotationDegrees = 90.2f;
            constexpr float sunElevationDegrees = 28.5f;
            auto& direction = defaultSettings_.sunDirection;
            direction.y = -horizontal * std::tan(glm::radians(sunElevationDegrees));
            direction = glm::normalize(direction);
        }
    }
    resetSettings();

    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
    sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sampler.maxLod = VK_LOD_CLAMP_NONE;
    sampler.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    check(vkCreateSampler(device_, &sampler, nullptr, &environmentSampler_),
          "Create environment sampler");
}

VulkanRenderer::Image VulkanRenderer::precomputeEnvironment(const char* shaderFilename,
                                                            VkExtent2D extent, uint32_t mipLevels,
                                                            bool sheen)
{
    struct Parameters
    {
        float roughness;
        uint32_t sheen;
    };
    constexpr VkFormat format = VK_FORMAT_R32G32B32A32_SFLOAT;
    VkFormatProperties properties;
    vkGetPhysicalDeviceFormatProperties(physicalDevice_, format, &properties);
    constexpr VkFormatFeatureFlags required = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT |
                                              VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                              VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    if ((properties.optimalTilingFeatures & required) != required)
        throw std::runtime_error("RGBA32F storage and linear sampling are unsupported");
    constexpr VkImageUsageFlags usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    std::vector<VkImageView> mipViews(mipLevels);
    Image image = createImage(extent, format, usage, VK_IMAGE_ASPECT_COLOR_BIT, mipLevels);

    VkDescriptorSetLayout layout{};
    VkDescriptorPool pool{};
    VkPipelineLayout pipelineLayout{};
    VkPipeline pipeline{};
    const auto release = [&]
    {
        vkDestroyPipeline(device_, pipeline, nullptr);
        vkDestroyPipelineLayout(device_, pipelineLayout, nullptr);
        vkDestroyDescriptorPool(device_, pool, nullptr);
        vkDestroyDescriptorSetLayout(device_, layout, nullptr);
        for (auto view : mipViews)
            vkDestroyImageView(device_, view, nullptr);
    };
    try
    {
        const std::array<VkDescriptorSetLayoutBinding, 2> bindings{{
            {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        }};
        VkDescriptorSetLayoutCreateInfo layoutInfo{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        layoutInfo.bindingCount = static_cast<uint32_t>(bindings.size());
        layoutInfo.pBindings = bindings.data();
        check(vkCreateDescriptorSetLayout(device_, &layoutInfo, nullptr, &layout),
              "Create precompute layout");
        const std::array<VkDescriptorPoolSize, 2> sizes{{
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, mipLevels},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, mipLevels},
        }};
        VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        poolInfo.maxSets = mipLevels;
        poolInfo.poolSizeCount = static_cast<uint32_t>(sizes.size());
        poolInfo.pPoolSizes = sizes.data();
        check(vkCreateDescriptorPool(device_, &poolInfo, nullptr, &pool), "Create precompute pool");
        VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocate.descriptorPool = pool;
        allocate.descriptorSetCount = mipLevels;
        const std::vector<VkDescriptorSetLayout> layouts(mipLevels, layout);
        allocate.pSetLayouts = layouts.data();
        std::vector<VkDescriptorSet> descriptors(mipLevels);
        check(vkAllocateDescriptorSets(device_, &allocate, descriptors.data()),
              "Allocate precompute sets");
        const VkDescriptorImageInfo input{environmentSampler_, environment_.view,
                                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        for (uint32_t level = 0; level < mipLevels; ++level)
        {
            // Storage views expose one mip; each dispatch keeps its own descriptor set.
            VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            view.image = image.handle;
            view.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view.format = format;
            view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, 1, 0, 1};
            check(vkCreateImageView(device_, &view, nullptr, &mipViews[level]),
                  "Create precompute mip view");
            const VkDescriptorImageInfo output{VK_NULL_HANDLE, mipViews[level],
                                               VK_IMAGE_LAYOUT_GENERAL};
            std::array<VkWriteDescriptorSet, 2> writes{};
            for (uint32_t i = 0; i < writes.size(); ++i)
            {
                writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                writes[i].dstSet = descriptors[level];
                writes[i].dstBinding = i;
                writes[i].descriptorCount = 1;
            }
            writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[0].pImageInfo = &input;
            writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            writes[1].pImageInfo = &output;
            vkUpdateDescriptorSets(device_, static_cast<uint32_t>(writes.size()), writes.data(), 0,
                                   nullptr);
        }
        const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Parameters)};
        VkPipelineLayoutCreateInfo pipelineLayoutInfo{
            VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pipelineLayoutInfo.setLayoutCount = 1;
        pipelineLayoutInfo.pSetLayouts = &layout;
        pipelineLayoutInfo.pushConstantRangeCount = 1;
        pipelineLayoutInfo.pPushConstantRanges = &push;
        check(vkCreatePipelineLayout(device_, &pipelineLayoutInfo, nullptr, &pipelineLayout),
              "Create precompute pipeline layout");
        pipeline = createComputePipeline(device_, pipelineLayout, shaderFilename);

        beginUpload(commandBuffer_);
        VkImageMemoryBarrier2 source{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        source.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        source.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
        source.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        source.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        source.oldLayout = source.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        source.srcQueueFamilyIndex = source.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        source.image = environment_.handle;
        source.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, 1};
        VkImageMemoryBarrier2 destination = source;
        destination.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
        destination.srcAccessMask = 0;
        destination.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        destination.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        destination.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        destination.image = image.handle;
        destination.subresourceRange.levelCount = mipLevels;
        const std::array barriers{source, destination};
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependency.imageMemoryBarrierCount = static_cast<uint32_t>(barriers.size());
        dependency.pImageMemoryBarriers = barriers.data();
        vkCmdPipelineBarrier2(commandBuffer_, &dependency);
        vkCmdBindPipeline(commandBuffer_, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        for (uint32_t level = 0; level < mipLevels; ++level)
        {
            // Inverse of Filament's normalized LOD = roughness * (2 - roughness).
            const float lod = mipLevels > 1 ? float(level) / float(mipLevels - 1) : 0.0f;
            const Parameters parameters{1.0f - std::sqrt(1.0f - lod), sheen ? 1u : 0u};
            vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout,
                                    0, 1, &descriptors[level], 0, nullptr);
            vkCmdPushConstants(commandBuffer_, pipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0,
                               sizeof(parameters), &parameters);
            vkCmdDispatch(commandBuffer_, (std::max(extent.width >> level, 1u) + 7) / 8,
                          (std::max(extent.height >> level, 1u) + 7) / 8, 1);
        }
        destination.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        destination.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        destination.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        destination.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        destination.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        destination.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        dependency.imageMemoryBarrierCount = 1;
        dependency.pImageMemoryBarriers = &destination;
        vkCmdPipelineBarrier2(commandBuffer_, &dependency);
        endUpload(commandBuffer_);
    }
    catch (...)
    {
        release();
        destroyImage(image);
        throw;
    }
    release();
    std::cout << shaderFilename << ": " << extent.width << 'x' << extent.height << ", " << mipLevels
              << " mip(s)\n";
    return image;
}

void VulkanRenderer::generateMipmaps(const Image& image, VkExtent2D extent, uint32_t copiedLevels,
                                     uint32_t mipLevels, VkCommandBuffer command)
{
    VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image.handle;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &barrier;
    const auto finishLevels = [&](uint32_t first, uint32_t count)
    {
        barrier.subresourceRange.baseMipLevel = first;
        barrier.subresourceRange.levelCount = count;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        vkCmdPipelineBarrier2(command, &dependency);
    };
    if (copiedLevels == mipLevels)
    {
        finishLevels(0, mipLevels);
        return;
    }
    if (copiedLevels > 1)
        finishLevels(0, copiedLevels - 1);

    const uint32_t lastCopied = copiedLevels - 1;
    int32_t width = static_cast<int32_t>(std::max(extent.width >> lastCopied, 1u));
    int32_t height = static_cast<int32_t>(std::max(extent.height >> lastCopied, 1u));
    barrier.subresourceRange.levelCount = 1;
    for (uint32_t level = copiedLevels; level < mipLevels; ++level)
    {
        // Use the last supplied level as the source for the missing tail.
        barrier.subresourceRange.baseMipLevel = level - 1;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_BLIT_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier2(command, &dependency);
        const int32_t nextWidth = std::max(width / 2, 1), nextHeight = std::max(height / 2, 1);
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, 1};
        blit.srcOffsets[1] = {width, height, 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
        blit.dstOffsets[1] = {nextWidth, nextHeight, 1};
        vkCmdBlitImage(command, image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image.handle,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_BLIT_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        vkCmdPipelineBarrier2(command, &dependency);
        width = nextWidth;
        height = nextHeight;
    }
    finishLevels(mipLevels - 1, 1);
}

void VulkanRenderer::updateShadowCasters(std::span<const ModelInstance> scene)
{
    const auto caster = [](const ModelInstance& instance)
    {
        return ShadowCaster{instance.model.index, instance.transform, instance.materialVariant,
                            instance.pose ? instance.pose->revision : 0};
    };
    if (std::ranges::equal(scene, shadowCasters_, {}, caster))
        return;
    cachedSunShadows_.clear();
    cachedLocalShadow_.reset();
    shadowCasters_.clear();
    std::ranges::transform(scene, std::back_inserter(shadowCasters_), caster);
}

void VulkanRenderer::createShadowResources()
{
    constexpr VkFormatFeatureFlags required =
        VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    for (auto format : {VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM})
    {
        VkFormatProperties properties;
        vkGetPhysicalDeviceFormatProperties(physicalDevice_, format, &properties);
        VkImageFormatProperties cube;
        if ((properties.optimalTilingFeatures & required) == required &&
            vkGetPhysicalDeviceImageFormatProperties(
                physicalDevice_, format, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
                VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT, &cube) == VK_SUCCESS)
        {
            depthFormat_ = format;
            break;
        }
    }
    if (!depthFormat_)
        throw std::runtime_error("No supported sampled depth format");
    const auto sampleCounts = [&](VkFormat format, VkImageUsageFlags usage)
    {
        VkImageFormatProperties properties;
        check(vkGetPhysicalDeviceImageFormatProperties(physicalDevice_, format, VK_IMAGE_TYPE_2D,
                                                       VK_IMAGE_TILING_OPTIMAL, usage, 0,
                                                       &properties),
              "Query image sample counts");
        return properties.sampleCounts;
    };
    VkPhysicalDeviceProperties deviceProperties;
    vkGetPhysicalDeviceProperties(physicalDevice_, &deviceProperties);
    const auto supported = deviceProperties.limits.framebufferColorSampleCounts &
                           deviceProperties.limits.framebufferDepthSampleCounts &
                           sampleCounts(hdrFormat, msaaColorUsage) &
                           sampleCounts(depthFormat_, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
    msaaSamples_ = supported & VK_SAMPLE_COUNT_4_BIT   ? VK_SAMPLE_COUNT_4_BIT
                   : supported & VK_SAMPLE_COUNT_2_BIT ? VK_SAMPLE_COUNT_2_BIT
                                                       : VK_SAMPLE_COUNT_1_BIT;
    shadowMap_ =
        createImage(shadowExtent, depthFormat_,
                    VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                    VK_IMAGE_ASPECT_DEPTH_BIT, 1, VK_SAMPLE_COUNT_1_BIT,
                    RenderSettings::maxShadowCascades);
    pointShadowMap_ =
        createImage(pointShadowExtent, depthFormat_,
                    VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                    VK_IMAGE_ASPECT_DEPTH_BIT, 1, VK_SAMPLE_COUNT_1_BIT, 6, true);
    spotShadowMap_ =
        createImage(pointShadowExtent, depthFormat_,
                    VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                    VK_IMAGE_ASPECT_DEPTH_BIT);
    const auto createLayerViews = [&](const Image& image, std::span<VkImageView> layers)
    {
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = image.handle;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = depthFormat_;
        for (uint32_t layer = 0; layer < layers.size(); ++layer)
        {
            view.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, layer, 1};
            check(vkCreateImageView(device_, &view, nullptr, &layers[layer]), "Create shadow layer");
        }
    };
    createLayerViews(shadowMap_, shadowLayers_);
    createLayerViews(pointShadowMap_, pointShadowFaces_);
    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.magFilter = sampler.minFilter = VK_FILTER_NEAREST;
    sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW =
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    sampler.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
    check(vkCreateSampler(device_, &sampler, nullptr, &shadowSampler_), "Create shadow sampler");
    // All descriptors need valid layouts, including the inactive local shadow image.
    beginUpload(commandBuffer_);
    std::array<VkImageMemoryBarrier2, 3> barriers{};
    const std::array images{shadowMap_.handle, pointShadowMap_.handle, spotShadowMap_.handle};
    const std::array layerCounts{uint32_t(shadowLayers_.size()), uint32_t(pointShadowFaces_.size()), 1u};
    for (size_t i = 0; i < barriers.size(); ++i)
    {
        auto& barrier = barriers[i];
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = images[i];
        barrier.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, layerCounts[i]};
    }
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.imageMemoryBarrierCount = static_cast<uint32_t>(barriers.size());
    dependency.pImageMemoryBarriers = barriers.data();
    vkCmdPipelineBarrier2(commandBuffer_, &dependency);
    endUpload(commandBuffer_);
}

void VulkanRenderer::createDescriptors()
{
    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
    sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW =
        VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampler.maxLod = VK_LOD_CLAMP_NONE;
    check(vkCreateSampler(device_, &sampler, nullptr, &sampler_), "Create sampler");
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW =
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.maxLod = 0.0f;
    check(vkCreateSampler(device_, &sampler, nullptr, &clampSampler_), "Create clamp sampler");
    sampler.maxLod = VK_LOD_CLAMP_NONE;
    check(vkCreateSampler(device_, &sampler, nullptr, &transmissionSampler_),
          "Create transmission sampler");
    sceneBuffer_ =
        createBuffer(sizeof(SceneData), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    check(vkMapMemory(device_, sceneBuffer_.memory, 0, sizeof(SceneData), 0, &sceneMapped_),
          "Map scene uniform buffer");
    emptyGeometryBuffer_ = createBuffer(sizeof(glm::vec4), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    std::array<VkDescriptorSetLayoutBinding, materialBindingCount> bindings{{
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
         VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {5, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {6, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {7, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {8, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {9, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {10, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {11, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {12, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {13, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
    }};
    for (uint32_t i = advancedTextureBase; i < bindings.size(); ++i)
        bindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                       VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    layout.bindingCount = static_cast<uint32_t>(bindings.size());
    layout.pBindings = bindings.data();
    check(vkCreateDescriptorSetLayout(device_, &layout, nullptr, &descriptorLayout_),
          "Create descriptor layout");
    // Metering shares the HDR input with postprocessing and writes one sum per workgroup.
    const VkDescriptorSetLayoutBinding meterOutput{
        5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    std::array postprocessBindings{bindings[0], bindings[1], bindings[2], bindings[3], bindings[4],
                                   meterOutput};
    postprocessBindings[3].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    postprocessBindings[0].stageFlags |= VK_SHADER_STAGE_COMPUTE_BIT;
    layout.bindingCount = static_cast<uint32_t>(postprocessBindings.size());
    layout.pBindings = postprocessBindings.data();
    check(vkCreateDescriptorSetLayout(device_, &layout, nullptr, &postprocessDescriptorLayout_),
          "Create postprocess descriptor layout");
    layout.bindingCount = 1;
    layout.pBindings = bindings.data();
    check(vkCreateDescriptorSetLayout(device_, &layout, nullptr, &filterDescriptorLayout_),
          "Create filter descriptor layout");
    const std::array<VkDescriptorSetLayoutBinding, 3> poseBindings{{
        {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
         VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
    }};
    layout.bindingCount = static_cast<uint32_t>(poseBindings.size());
    layout.pBindings = poseBindings.data();
    check(vkCreateDescriptorSetLayout(device_, &layout, nullptr, &jointLayout_),
          "Create pose layout");
    const std::array<VkDescriptorPoolSize, 4> sizes{{
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 11},
        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4},
    }};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = 10; // Pose, postprocess, six filter and two transmission sets.
    pool.poolSizeCount = static_cast<uint32_t>(sizes.size());
    pool.pPoolSizes = sizes.data();
    check(vkCreateDescriptorPool(device_, &pool, nullptr, &descriptorPool_),
          "Create descriptor pool");
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = descriptorPool_;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &jointLayout_;
    check(vkAllocateDescriptorSets(device_, &allocate, &jointSet_), "Allocate pose set");
    allocate.pSetLayouts = &postprocessDescriptorLayout_;
    check(vkAllocateDescriptorSets(device_, &allocate, &postprocessSet_),
          "Allocate postprocess set");
    const VkDescriptorBufferInfo buffer{sceneBuffer_.handle, 0, sizeof(SceneData)};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = postprocessSet_;
    write.dstBinding = 1;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    write.pBufferInfo = &buffer;
    vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
    const std::array imageLayouts{filterDescriptorLayout_, filterDescriptorLayout_,
                                  filterDescriptorLayout_};
    allocate.descriptorSetCount = static_cast<uint32_t>(imageLayouts.size());
    allocate.pSetLayouts = imageLayouts.data();
    check(vkAllocateDescriptorSets(device_, &allocate, bloom_.sets.data()), "Allocate Bloom sets");
    check(vkAllocateDescriptorSets(device_, &allocate, ssao_.sets.data()), "Allocate SSAO sets");
    allocate.descriptorSetCount = static_cast<uint32_t>(transmissionSets_.size());
    check(vkAllocateDescriptorSets(device_, &allocate, transmissionSets_.data()),
          "Allocate transmission sets");
    // Opaque draws share the transmission shader and need a valid fallback descriptor.
    writeSampledImage(transmissionSets_[0], 0, prefilteredEnvironment_.view, transmissionSampler_);
}

void VulkanRenderer::writeSampledImage(VkDescriptorSet set, uint32_t binding, VkImageView view,
                                       VkSampler sampler)
{
    const VkDescriptorImageInfo image{sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set;
    write.dstBinding = binding;
    write.descriptorCount = 1;
    write.descriptorType = sampler ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER
                                   : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    write.pImageInfo = &image;
    vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
}

void VulkanRenderer::createModelDescriptors(ModelResources& model)
{
    const auto count = static_cast<uint32_t>(model.materials.size());
    const std::array<VkDescriptorPoolSize, 3> sizes{{
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, count * materialSamplerCount},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, count * 2},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, count},
    }};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = count;
    pool.poolSizeCount = static_cast<uint32_t>(sizes.size());
    pool.pPoolSizes = sizes.data();
    check(vkCreateDescriptorPool(device_, &pool, nullptr, &model.pool), "Create material pool");
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = model.pool;
    allocate.descriptorSetCount = count;
    const std::vector<VkDescriptorSetLayout> layouts(count, descriptorLayout_);
    allocate.pSetLayouts = layouts.data();
    model.sets.resize(count);
    check(vkAllocateDescriptorSets(device_, &allocate, model.sets.data()),
          "Allocate material descriptor sets");
    const VkDescriptorBufferInfo buffer{sceneBuffer_.handle, 0, sizeof(SceneData)};
    const VkDescriptorBufferInfo geometry{model.geometryData.handle ? model.geometryData.handle
                                                                    : emptyGeometryBuffer_.handle,
                                          0, VK_WHOLE_SIZE};
    const auto lightingView = model.environment.view;
    const VkDescriptorBufferInfo irradiance{
        lightingView ? model.irradiance.handle : irradiance_.handle, 0, sizeof(IrradianceSH)};
    const VkDescriptorImageInfo prefiltered{
        environmentSampler_, lightingView ? lightingView : prefilteredEnvironment_.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo sheenEnvironment{
        environmentSampler_, lightingView ? lightingView : prefilteredSheen_.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo brdf{clampSampler_, brdfLut_.view,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo shadow{shadowSampler_, shadowMap_.view,
                                       VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo pointShadow{shadowSampler_, pointShadowMap_.view,
                                            VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo spotShadow{shadowSampler_, spotShadowMap_.view,
                                           VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    const auto getSampler = [&](const TextureSampler& state)
    {
        if (state == TextureSampler{})
            return sampler_;
        const auto found = std::ranges::find_if(model.samplers,
                                                [&](const auto& entry)
                                                {
                                                    return entry.first == state;
                                                });
        if (found != model.samplers.end())
            return found->second;

        const auto addressMode = [](TextureWrap wrap)
        {
            switch (wrap)
            {
            case TextureWrap::MirroredRepeat:
                return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
            case TextureWrap::ClampToEdge:
                return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            default:
                return VK_SAMPLER_ADDRESS_MODE_REPEAT;
            }
        };
        VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        info.magFilter = state.nearestMag ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        info.minFilter = state.nearestMin ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        info.mipmapMode = state.mip == MipFilter::Linear ? VK_SAMPLER_MIPMAP_MODE_LINEAR
                                                         : VK_SAMPLER_MIPMAP_MODE_NEAREST;
        info.addressModeU = addressMode(state.wrapU);
        info.addressModeV = addressMode(state.wrapV);
        info.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        // A positive clamp keeps minification active while choosing mip level zero.
        info.maxLod = state.mip == MipFilter::None ? 0.25f : VK_LOD_CLAMP_NONE;
        auto& handle = model.samplers.emplace_back(state, VK_NULL_HANDLE).second;
        check(vkCreateSampler(device_, &info, nullptr, &handle), "Create material sampler");
        return handle;
    };
    for (size_t i = 0; i < model.materials.size(); ++i)
    {
        const auto& material = model.materials[i];
        std::array<VkDescriptorImageInfo, MaterialTextureCount> materialImages;
        for (size_t slot = 0; slot < materialImages.size(); ++slot)
        {
            const auto& texture = material.textures[slot];
            materialImages[slot] = {getSampler(texture.sampler), model.textures[texture.image].view,
                                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        }
        std::array<const VkDescriptorImageInfo*, materialBindingCount> images{
            &materialImages[BaseColorSlot],
            nullptr,
            &materialImages[NormalSlot],
            &materialImages[MetallicRoughnessSlot],
            &sheenEnvironment,
            nullptr,
            &prefiltered,
            &brdf,
            &materialImages[OcclusionSlot],
            &shadow,
            &materialImages[EmissiveSlot],
            &pointShadow,
            &spotShadow};
        for (uint32_t binding = advancedTextureBase; binding < materialBindingCount; ++binding)
            images[binding] = &materialImages[BaseTextureCount + binding - advancedTextureBase];
        std::array<VkWriteDescriptorSet, materialBindingCount> writes{};
        for (uint32_t binding = 0; binding < images.size(); ++binding)
        {
            auto& write = writes[binding];
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = model.sets[i];
            write.dstBinding = binding;
            write.descriptorCount = 1;
            write.pImageInfo = images[binding];
            write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            if (binding == 1 || binding == 5)
            {
                write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
                write.pBufferInfo = binding == 1 ? &buffer : &irradiance;
            }
            else if (binding == 13)
            {
                write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                write.pBufferInfo = &geometry;
            }
        }
        vkUpdateDescriptorSets(device_, static_cast<uint32_t>(writes.size()), writes.data(), 0,
                               nullptr);
    }
}

VulkanRenderer::TopologyPipelines& VulkanRenderer::geometryPipelines(PipelineType type)
{
    switch (type)
    {
    case PipelineType::Mesh:           return meshPipelines_;
    case PipelineType::Standard:       return standardPipelines_;
    case PipelineType::StandardMasked: return maskedPipelines_;
    case PipelineType::Transparent:    return transparentPipelines_;
    case PipelineType::Picking:        return pickingPipelines_;
    case PipelineType::Depth:          return depthPipelines_;
    default: throw std::logic_error("Expected a geometry pipeline");
    }
}

void VulkanRenderer::createPipeline(PipelineType type)
{
    const bool standard = type == PipelineType::Standard || type == PipelineType::StandardMasked;
    const bool transparent = type == PipelineType::Transparent;
    const bool mesh = type == PipelineType::Mesh || standard || transparent;
    const bool picking = type == PipelineType::Picking;
    const bool depthOnly = type == PipelineType::Depth;
    const bool geometry = mesh || picking || depthOnly;
    const bool ssao = type == PipelineType::Ssao;
    const bool bloom = type == PipelineType::Bloom;
    const bool filter = bloom || ssao;
    const bool postprocess = type == PipelineType::Postprocess;
    auto& pipelineLayout = filter        ? filterPipelineLayout_
                           : postprocess ? postprocessPipelineLayout_
                                         : pipelineLayout_;
    if (!pipelineLayout)
    {
        const VkPushConstantRange push{
            VkShaderStageFlags(filter ? VK_SHADER_STAGE_FRAGMENT_BIT
                                      : VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT),
            0, filter ? uint32_t(sizeof(glm::vec4)) : uint32_t(sizeof(PushConstants))};
        VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        const std::array sceneLayouts{descriptorLayout_, jointLayout_, filterDescriptorLayout_,
                                      filterDescriptorLayout_};
        layout.setLayoutCount = geometry ? static_cast<uint32_t>(sceneLayouts.size()) : 1;
        layout.pSetLayouts = filter        ? &filterDescriptorLayout_
                             : postprocess ? &postprocessDescriptorLayout_
                                           : sceneLayouts.data();
        layout.pushConstantRangeCount = postprocess ? 0 : 1;
        layout.pPushConstantRanges = &push;
        check(vkCreatePipelineLayout(device_, &layout, nullptr, &pipelineLayout),
              "Create pipeline layout");
    }

    std::array<VkShaderModule, 2> modules{};
    try
    {
        const std::string shader = standard            ? "standard"
                                   : depthOnly          ? "shadow"
                                   : picking            ? "picking"
                                   : mesh               ? "mesh"
                                   : ssao              ? "ssao"
                                   : bloom             ? "bloom"
                                                       : "postprocess";
        modules[0] = loadShader(device_, (shader + ".vertex.spv").c_str());
        const std::string fragment =
            type == PipelineType::StandardMasked ? "standard_masked" : shader;
        modules[1] = loadShader(device_, (fragment + ".fragment.spv").c_str());
        std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
        for (auto& stage : stages)
            stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = modules[0];
        stages[0].pName = "vertexMain";
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = modules[1];
        stages[1].pName = "fragmentMain";

        const VkVertexInputBindingDescription binding{0, sizeof(Vertex),
                                                      VK_VERTEX_INPUT_RATE_VERTEX};
        static_assert(sizeof(glm::vec2) == 2 * sizeof(float));
        const std::array<VkVertexInputAttributeDescription, 11> attributes{{
            {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, position)},
            {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, uv)},
            {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, color)},
            {3, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, normal)},
            {4, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, tangent)},
            {5, 0, VK_FORMAT_R32G32B32A32_SFLOAT,
             offsetof(Vertex, uv) + NormalSlot * sizeof(glm::vec2)},
            {6, 0, VK_FORMAT_R32G32B32A32_SFLOAT,
             offsetof(Vertex, uv) + OcclusionSlot * sizeof(glm::vec2)},
            {7, 0, VK_FORMAT_R16G16B16A16_UINT, offsetof(Vertex, joints)},
            {8, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, weights)},
            {9, 0, VK_FORMAT_R32G32_UINT, offsetof(Vertex, morph)},
            {10, 0, VK_FORMAT_R32_UINT, offsetof(Vertex, advancedUv)},
        }};
        const std::array shadowAttributes{attributes[0], attributes[1], attributes[2],
                                          attributes[7], attributes[8], attributes[9]};
        VkPipelineVertexInputStateCreateInfo vertex{
            VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vertex.vertexBindingDescriptionCount = geometry ? 1 : 0;
        vertex.pVertexBindingDescriptions = &binding;
        // Only the extended vertex shader consumes the final advanced UV attribute.
        vertex.vertexAttributeDescriptionCount =
            depthOnly || picking ? static_cast<uint32_t>(shadowAttributes.size())
            : standard ? static_cast<uint32_t>(attributes.size() - 1)
            : geometry ? static_cast<uint32_t>(attributes.size())
                       : 0;
        vertex.pVertexAttributeDescriptions =
            depthOnly || picking ? shadowAttributes.data() : attributes.data();
        VkPipelineInputAssemblyStateCreateInfo assembly{
            VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewport{
            VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport.viewportCount = viewport.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo raster{
            VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        raster.polygonMode = VK_POLYGON_MODE_FILL;
        raster.cullMode = VK_CULL_MODE_NONE;
        raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        raster.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo samples{
            VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        samples.rasterizationSamples = mesh ? sceneSamples_ : VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo depth{
            VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        depth.depthTestEnable = geometry;
        depth.depthWriteEnable = geometry && !transparent;
        // Camera passes use reversed Z. The shared depth pipeline also renders forward-Z shadows.
        depth.depthCompareOp = VK_COMPARE_OP_GREATER;
        VkPipelineColorBlendAttachmentState attachment{};
        attachment.blendEnable = transparent;
        attachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        attachment.colorBlendOp = VK_BLEND_OP_ADD;
        attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        attachment.alphaBlendOp = VK_BLEND_OP_ADD;
        attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                    VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        if (picking)
            attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT;
        VkPipelineColorBlendStateCreateInfo blend{
            VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        blend.attachmentCount = depthOnly ? 0 : 1;
        blend.pAttachments = &attachment;
        const std::array states{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
                                VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_FRONT_FACE,
                                VK_DYNAMIC_STATE_DEPTH_COMPARE_OP};
        VkPipelineDynamicStateCreateInfo dynamic{
            VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamic.dynamicStateCount = depthOnly ? 5 : geometry ? 4 : 2;
        dynamic.pDynamicStates = states.data();
        VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
        rendering.colorAttachmentCount = depthOnly ? 0 : 1;
        rendering.pColorAttachmentFormats = postprocess ? &format_
                                            : picking   ? &objectIdFormat
                                            : ssao      ? &aoFormat
                                                        : &hdrFormat;
        rendering.depthAttachmentFormat = geometry ? depthFormat_ : VK_FORMAT_UNDEFINED;
        VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        info.pNext = &rendering;
        info.stageCount = static_cast<uint32_t>(stages.size());
        info.pStages = stages.data();
        info.pVertexInputState = &vertex;
        info.pInputAssemblyState = &assembly;
        info.pViewportState = &viewport;
        info.pRasterizationState = &raster;
        info.pMultisampleState = &samples;
        info.pDepthStencilState = &depth;
        info.pColorBlendState = &blend;
        info.pDynamicState = &dynamic;
        info.layout = pipelineLayout;
        if (geometry)
        {
            auto& pipelines = geometryPipelines(type);
            constexpr std::array topologies{VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
                                            VK_PRIMITIVE_TOPOLOGY_LINE_LIST,
                                            VK_PRIMITIVE_TOPOLOGY_POINT_LIST};
            static_assert(topologies.size() == TopologyPipelines{}.size());
            for (size_t i = 0; i < pipelines.size(); ++i)
            {
                assembly.topology = topologies[i];
                check(vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &info, nullptr,
                                                &pipelines[i]),
                      "Create geometry pipeline");
            }
            if (depthOnly)
            {
                // Opaque sun casters only need rasterized depth. Masks still need alpha testing,
                // and local lights write radial depth in the fragment shader.
                assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
                info.stageCount = 1;
                check(vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &info, nullptr,
                                                &opaqueSunDepth_),
                      "Create opaque sun depth pipeline");
            }
        }
        else
        {
            auto& pipeline = ssao ? ssao_.pipeline : bloom ? bloom_.pipeline : postprocessPipeline_;
            check(vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline),
                  "Create graphics pipeline");
        }
    }
    catch (...)
    {
        for (auto module : modules)
            vkDestroyShaderModule(device_, module, nullptr);
        throw;
    }
    // Pipeline creation consumes the shader code; modules need not stay alive.
    for (auto module : modules)
        vkDestroyShaderModule(device_, module, nullptr);
}

void VulkanRenderer::destroyPipelines(TopologyPipelines& pipelines)
{
    for (auto& pipeline : pipelines)
    {
        vkDestroyPipeline(device_, pipeline, nullptr);
        pipeline = VK_NULL_HANDLE;
    }
}

void VulkanRenderer::createRenderTargets(VkExtent2D size, VkSampleCountFlagBits samples)
{
    destroyRenderTargets();
    sceneExtent_ = size;
    halfExtent_ = {(size.width + 1) / 2, (size.height + 1) / 2};
    if (samples != sceneSamples_)
    {
        destroyPipelines(meshPipelines_);
        destroyPipelines(standardPipelines_);
        destroyPipelines(maskedPipelines_);
        destroyPipelines(transparentPipelines_);
        sceneSamples_ = samples;
    }
    depth_ = createImage(size, depthFormat_, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                         VK_IMAGE_ASPECT_DEPTH_BIT, 1, sceneSamples_);
    if (sceneSamples_ != VK_SAMPLE_COUNT_1_BIT)
        msaaColor_ = createImage(size, hdrFormat, msaaColorUsage, VK_IMAGE_ASPECT_COLOR_BIT, 1,
                                 sceneSamples_);
    VkFormatProperties properties;
    vkGetPhysicalDeviceFormatProperties(physicalDevice_, hdrFormat, &properties);
    constexpr VkFormatFeatureFlags required =
        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
        VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT |
        VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
    if ((properties.optimalTilingFeatures & required) != required)
        throw std::runtime_error("RGBA16F color blending, sampling or blitting is unsupported");
    hdrColor_ = createImage(size, hdrFormat,
                            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                            VK_IMAGE_ASPECT_COLOR_BIT);
    writeSampledImage(postprocessSet_, 0, hdrColor_.view, clampSampler_);
    objectIds_ = createImage(size, objectIdFormat,
                             VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                 VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                             VK_IMAGE_ASPECT_COLOR_BIT);
    writeSampledImage(postprocessSet_, 3, objectIds_.view, VK_NULL_HANDLE);
    for (auto type : {PipelineType::Mesh, PipelineType::Standard, PipelineType::StandardMasked,
                      PipelineType::Transparent})
        if (!geometryPipelines(type).front())
            createPipeline(type);
}

void VulkanRenderer::prepareFilter(ScreenFilter& filter, PipelineType type, VkImageView source,
                                   VkSampler sampler)
{
    if (filter.images[0].view)
        return;
    constexpr auto usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    const auto format = type == PipelineType::Ssao ? aoFormat : hdrFormat;
    for (auto& image : filter.images)
        image = createImage(halfExtent_, format, usage, VK_IMAGE_ASPECT_COLOR_BIT);
    writeSampledImage(filter.sets[0], 0, source, sampler);
    for (size_t i = 0; i < filter.images.size(); ++i)
        writeSampledImage(filter.sets[i + 1], 0, filter.images[i].view, clampSampler_);
    if (!filter.pipeline)
        createPipeline(type);
}

void VulkanRenderer::prepareSsao()
{
    if (!aoDepth_.view)
        aoDepth_ =
            createImage(halfExtent_, depthFormat_,
                        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                        VK_IMAGE_ASPECT_DEPTH_BIT);
    prepareFilter(ssao_, PipelineType::Ssao, aoDepth_.view, shadowSampler_);
}

void VulkanRenderer::preparePicking(const FrameDraws& draws)
{
    if (!pickingDepth_.view)
        pickingDepth_ = createImage(sceneExtent_, depthFormat_,
                                    VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                                    VK_IMAGE_ASPECT_DEPTH_BIT);
    if (!pickingPipelines_.front())
        createPipeline(PipelineType::Picking);
    if (draws.pickPixel && !pickReadback_.handle)
        pickReadback_ = createBuffer(sizeof(uint32_t), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                         VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
}

void VulkanRenderer::preparePostprocess(bool bloom)
{
    if (bloom)
        prepareFilter(bloom_, PipelineType::Bloom, hdrColor_.view, clampSampler_);
    const auto view = bloom ? bloom_.images[0].view : hdrColor_.view;
    if (view != boundBloomView_)
    {
        writeSampledImage(postprocessSet_, 2, view, clampSampler_);
        boundBloomView_ = view;
    }
}

void VulkanRenderer::createSwapchain()
{
    int width, height;
    glfwGetFramebufferSize(window_, &width, &height);
    while (width == 0 || height == 0 || glfwGetWindowAttrib(window_, GLFW_ICONIFIED))
    {
        if (glfwWindowShouldClose(window_))
            return;
        glfwWaitEvents();
        glfwGetFramebufferSize(window_, &width, &height);
    }
    // Recreation waits for all queues; ordinary frames use a fence.
    {
        auto lock = lockQueues();
        check(vkDeviceWaitIdle(device_), "Wait before swapchain recreation");
    }
    destroySwapchain();
    VkSurfaceCapabilitiesKHR capabilities;
    check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice_, surface_, &capabilities),
          "Query surface capabilities");
    if (!(capabilities.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))
        throw std::runtime_error("Surface does not support color attachments");
    uint32_t count = 0;
    check(vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice_, surface_, &count, nullptr),
          "Query surface formats");
    std::vector<VkSurfaceFormatKHR> formats(count);
    check(vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice_, surface_, &count, formats.data()),
          "Query surface formats");
    if (formats.empty())
        throw std::runtime_error("Surface has no supported format");
    auto selected = formats.front();
    for (auto format : formats)
        if ((format.format == VK_FORMAT_B8G8R8A8_SRGB ||
             format.format == VK_FORMAT_R8G8B8A8_SRGB) &&
            format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
        {
            selected = format;
            if (format.format == VK_FORMAT_B8G8R8A8_SRGB)
                break;
        }
    if (selected.format == VK_FORMAT_UNDEFINED)
        selected.format = VK_FORMAT_B8G8R8A8_SRGB;
    if ((selected.format != VK_FORMAT_B8G8R8A8_SRGB &&
         selected.format != VK_FORMAT_R8G8B8A8_SRGB) ||
        selected.colorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
        throw std::runtime_error("An sRGB swapchain format is required");
    const bool formatChanged = format_ != selected.format;
    format_ = selected.format;
    extent_ = capabilities.currentExtent;
    if (extent_.width == UINT32_MAX)
    {
        extent_.width = std::clamp(static_cast<uint32_t>(width), capabilities.minImageExtent.width,
                                   capabilities.maxImageExtent.width);
        extent_.height =
            std::clamp(static_cast<uint32_t>(height), capabilities.minImageExtent.height,
                       capabilities.maxImageExtent.height);
    }
    uint32_t imageCount = capabilities.minImageCount + 1;
    if (capabilities.maxImageCount)
        imageCount = std::min(imageCount, capabilities.maxImageCount);
    VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    info.surface = surface_;
    info.minImageCount = imageCount;
    info.imageFormat = format_;
    info.imageColorSpace = selected.colorSpace;
    info.imageExtent = extent_;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    const std::array families{graphicsFamily_, presentFamily_};
    info.imageSharingMode =
        graphicsFamily_ == presentFamily_ ? VK_SHARING_MODE_EXCLUSIVE : VK_SHARING_MODE_CONCURRENT;
    if (info.imageSharingMode == VK_SHARING_MODE_CONCURRENT)
    {
        info.queueFamilyIndexCount = 2;
        info.pQueueFamilyIndices = families.data();
    }
    info.preTransform = capabilities.currentTransform;
    for (auto alpha :
         {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
          VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR})
        if (capabilities.supportedCompositeAlpha & alpha)
        {
            info.compositeAlpha = alpha;
            break;
        }
    info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    info.clipped = VK_TRUE;
    check(vkCreateSwapchainKHR(device_, &info, nullptr, &swapchain_), "Create swapchain");
    check(vkGetSwapchainImagesKHR(device_, swapchain_, &count, nullptr), "Get swapchain images");
    images_.resize(count);
    check(vkGetSwapchainImagesKHR(device_, swapchain_, &count, images_.data()),
          "Get swapchain images");
    views_.resize(count);
    rendered_.resize(count);
    for (uint32_t i = 0; i < count; ++i)
    {
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = images_[i];
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = format_;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        check(vkCreateImageView(device_, &view, nullptr, &views_[i]), "Create image view");
        VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        check(vkCreateSemaphore(device_, &semaphore, nullptr, &rendered_[i]),
              "Create present semaphore");
    }
    if (!postprocessPipeline_ || formatChanged)
    {
        vkDestroyPipeline(device_, postprocessPipeline_, nullptr);
        postprocessPipeline_ = VK_NULL_HANDLE;
        createPipeline(PipelineType::Postprocess);
    }
    resized_ = false;
}

void* VulkanRenderer::mapPoseBuffer(Buffer& buffer, VkDeviceSize& capacity, VkDeviceSize bytes,
                                    uint32_t binding, bool hasData)
{
    if (bytes > capacity)
    {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(physicalDevice_, &properties);
        if (bytes > properties.limits.maxStorageBufferRange)
            throw std::runtime_error("Scene pose exceeds the device storage buffer limit");
        const auto size = std::min<VkDeviceSize>(std::max(bytes, capacity * 2),
                                                 properties.limits.maxStorageBufferRange);
        auto replacement = createBuffer(size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                            VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        destroyBuffer(buffer);
        buffer = replacement;
        capacity = size;
        const VkDescriptorBufferInfo info{buffer.handle, 0, size};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = jointSet_;
        write.dstBinding = binding;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        write.pBufferInfo = &info;
        vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
    }
    if (!hasData)
        return nullptr;
    void* mapped = nullptr;
    check(vkMapMemory(device_, buffer.memory, 0, bytes, 0, &mapped), "Map scene pose buffer");
    return mapped;
}

void VulkanRenderer::uploadPose(std::span<const RenderInstance> instances, size_t jointCount,
                                size_t morphCount, size_t materialCount)
{
    const auto upload = [&]<typename T>(Buffer& buffer, VkDeviceSize& capacity, size_t count,
                                        uint32_t binding, uint32_t RenderInstance::* offset,
                                        std::span<const T> RenderInstance::* values)
    {
        auto* mapped = static_cast<std::byte*>(
            mapPoseBuffer(buffer, capacity, count * sizeof(T), binding, count > 1));
        if (!mapped)
            return;
        for (const auto& instance : instances)
            if (const auto first = instance.*offset)
            {
                const auto data = instance.*values;
                std::memcpy(mapped + first * sizeof(T), data.data(), data.size_bytes());
            }
        vkUnmapMemory(device_, buffer.memory);
    };
    upload(jointBuffer_, jointBufferSize_, jointCount, 0, &RenderInstance::jointOffset,
           &RenderInstance::joints);
    upload(morphWeightBuffer_, morphWeightBufferSize_, morphCount, 1, &RenderInstance::morphOffset,
           &RenderInstance::weights);
    auto* mapped = static_cast<std::byte*>(mapPoseBuffer(materialBuffer_, materialBufferSize_,
                                                         materialCount * sizeof(GpuMaterial), 2,
                                                         materialCount > 1));
    if (!mapped)
        return;
    for (const auto& instance : instances)
        for (const auto& material : instance.materials)
            if (material.gpuIndex)
            {
                GpuMaterial gpu{};
                gpu.advanced = material.advanced;
                if (material.animatedUv)
                    for (size_t slot = 0; slot < gpu.uv.size(); ++slot)
                    {
                        const auto& uv = material.uv[slot];
                        const float c = std::cos(uv.rotation), s = std::sin(uv.rotation);
                        gpu.uv[slot] = {
                            {c * uv.scale.x, -s * uv.scale.x, s * uv.scale.y, c * uv.scale.y},
                            glm::vec4(uv.offset, 0.0f, 0.0f)};
                    }
                const size_t index = instance.materialOffset + material.gpuIndex;
                std::memcpy(mapped + index * sizeof(gpu), &gpu, sizeof(gpu));
            }
    vkUnmapMemory(device_, materialBuffer_.memory);
}

namespace
{
struct DrawCuller
{
    const glm::mat4& clip;
    std::span<const glm::vec4> casterPlanes{};
    const ModelInstance* testedInstance{};
    uint32_t testedNode{};
    bool nodeOutside{};

    bool visible(const ModelInstance& instance, const Draw& part)
    {
        // Rigid bounds do not cover skinning or morph animation.
        if (part.skin != noSkin || part.morphCount)
            return true;
        if (&instance != testedInstance || part.node != testedNode)
        {
            testedInstance = &instance;
            testedNode = part.node;
            const auto& bounds = instance.model.scene->nodes[part.node].meshBounds;
            nodeOutside = bounds && outsideFrustum(*bounds, instance.nodeTransform(part.node), clip,
                                                   casterPlanes);
        }
        return !nodeOutside;
    }
};
} // namespace

VulkanRenderer::FrameDraws VulkanRenderer::collectDraws(std::span<const RenderInstance> instances,
                                                       const glm::mat4& view, const glm::mat4& clip,
                                                       bool collectShadowCasters) const
{
    FrameDraws lists;
    DrawCuller cameraCull{clip};
    for (auto instance = instances.begin(); instance != instances.end(); ++instance)
    {
        const auto& source = *instance->source;
        if (source.selected)
            lists.selectedId = instance->objectId;
        const auto& model = models_[source.model.index];
        for (const auto& part : model.draws)
        {
            if (!source.nodeVisible(part.node) || !part.usesVariant(source.materialVariant))
                continue;
            const auto& material = model.materials[part.materialIndex];
            const bool blend = material.alphaMode == AlphaMode::Blend;
            const bool transmission =
                instance->materials[part.materialIndex].advanced.transmission.x > 0.0f;
            DrawItem item{&*instance, &model, &part};
            // A caster outside the camera can still shadow something inside it.
            if (collectShadowCasters && !blend && !transmission)
                lists.shadowCasters.push_back(item);
            if (!cameraCull.visible(source, part))
            {
                ++lists.culled;
                continue;
            }
            lists.needsTransmissionBackground |= transmission;
            if (!blend && transmission)
            {
                lists.transmissive.push_back(item);
                continue;
            }
            const auto center = source.nodeTransform(part.node) * glm::vec4(part.center, 1);
            const float depth = (view * center).z;
            item.viewDepth = std::isfinite(depth) ? depth : 0.0f;
            (blend ? lists.blended : lists.opaque).push_back(item);
        }
    }
    // Front to back, preserving submission order within each bucket. The top 10 float bits
    // retain the exponent and one mantissa bit, giving two buckets per doubling of distance.
    const auto zBucket = [](const DrawItem& item)
    {
        const float distance = std::max(0.0f, -item.viewDepth);
        return std::bit_cast<uint32_t>(distance) >> 22;
    };
    std::ranges::stable_sort(lists.opaque, {}, zBucket);
    // Blending still needs the full view-space Z, farthest (most negative) first.
    std::ranges::stable_sort(lists.blended, {}, &DrawItem::viewDepth);
    return lists;
}

void VulkanRenderer::recordGeometry(std::span<const DrawItem> draws, PipelineType type,
                                    int shadowView, VkPipeline opaqueDepth)
{
    if (draws.empty())
        return;
    const bool transparent = type == PipelineType::Transparent;
    const auto& pipelines = geometryPipelines(type);
    vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout_, 1, 1,
                            &jointSet_, 0, nullptr);
    VkPipeline boundPipeline = VK_NULL_HANDLE;
    const ModelResources* boundModel = nullptr;
    VkDescriptorSet boundDescriptor{};
    VkCullModeFlags boundCull = VK_CULL_MODE_FLAG_BITS_MAX_ENUM;
    VkFrontFace boundWinding = VK_FRONT_FACE_MAX_ENUM;
    for (const auto& item : draws)
    {
        const auto& instance = *item.instance;
        const auto& part = *item.part;
        const auto& source = *instance.source;
        const auto& model = *item.model;
        const auto& material = model.materials[part.materialIndex];
        const auto& values = instance.materials[part.materialIndex];
        const auto materialIndex = values.gpuIndex ? instance.materialOffset + values.gpuIndex : 0;
        const bool skinned = part.skin != noSkin;
        const auto transform = skinned ? source.transform : source.nodeTransform(part.node);
        const float determinant = glm::determinant(glm::mat3(transform));
        if (!std::isfinite(determinant))
            continue;
        const bool depthOnly = opaqueDepth && material.alphaMode == AlphaMode::Opaque &&
                               part.topology == PrimitiveTopology::Triangles;
        const auto topology = static_cast<size_t>(part.topology);
        auto pipeline = depthOnly ? opaqueDepth : pipelines[topology];
        // Index zero uses default material extensions. Animated UVs also need the full path.
        if (type == PipelineType::Mesh && materialIndex == 0)
            pipeline = material.alphaMode == AlphaMode::Mask ? maskedPipelines_[topology]
                                                             : standardPipelines_[topology];
        if (pipeline != boundPipeline)
        {
            vkCmdBindPipeline(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            boundPipeline = pipeline;
        }
        // Cube projections omit the screen Y flip. A mirrored node also reverses winding.
        const bool clockwise = (shadowView >= 0) != (determinant < 0.0f);
        if (&model != boundModel)
        {
            const VkDeviceSize offset = 0;
            vkCmdBindVertexBuffers(commandBuffer_, 0, 1, &model.vertices.handle, &offset);
            vkCmdBindIndexBuffer(commandBuffer_, model.indices.handle, 0, VK_INDEX_TYPE_UINT32);
            boundModel = &model;
        }
        const VkCullModeFlags cull = material.doubleSided && values.advanced.transmission.y == 0.0f
                                         ? VK_CULL_MODE_NONE
                                         : VK_CULL_MODE_BACK_BIT;
        if (cull != boundCull)
        {
            vkCmdSetCullMode(commandBuffer_, cull);
            boundCull = cull;
        }
        const auto descriptor = model.sets[part.materialIndex];
        if (descriptor != boundDescriptor)
        {
            vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    pipelineLayout_, 0, 1, &descriptor, 0, nullptr);
            boundDescriptor = descriptor;
        }
        float alphaCutoff = material.alphaMode == AlphaMode::Mask ? values.alphaCutoff : -1.0f;
        // A blended pixel has no unique owner. Pick the nearest non-negligible layer.
        if (type == PipelineType::Picking && material.alphaMode == AlphaMode::Blend)
            alphaCutoff = 0.01f;
        const PushConstants constants{
            transform,
            values.baseColorFactor,
            glm::vec4(values.normalScale, values.metallicFactor, values.roughnessFactor,
                      settings.ambientOcclusion ? values.occlusionStrength : 0.0f),
            values.emissiveFactor * values.emissiveStrength *
                (settings.emissive ? settings.emissiveStrength : 0.0f),
            skinned ? instance.jointOffset + part.skin : 0,
            alphaCutoff,
            type == PipelineType::Picking ? static_cast<int32_t>(instance.objectId) : shadowView,
            (transparent ? blendFlag : 0) | (material.unlit ? unlitFlag : 0) |
                (part.flatMorphNormals ? flatMorphNormalsFlag : 0) |
                (part.deriveTangent ? deriveTangentFlag : 0) |
                (part.topology != PrimitiveTopology::Triangles ? nonTriangleFlag : 0) |
                (!part.hasNormals ? noNormalsFlag : 0) |
                (values.animatedUv ? animatedUvFlag : 0) |
                (model.environment.view ? authoredIblFlag : 0) |
                (model.textures[material.textures[NormalSlot].image].format == VK_FORMAT_BC5_UNORM_BLOCK
                     ? bc5NormalFlag : 0) |
                (materialIndex << materialIndexShift),
            part.morphCount
                ? instance.morphOffset + source.model.scene->nodes[part.node].morphOffset
                : 0};
        vkCmdPushConstants(commandBuffer_, pipelineLayout_,
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(constants), &constants);
        const auto winding = clockwise ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
        if (winding != boundWinding)
        {
            vkCmdSetFrontFace(commandBuffer_, winding);
            boundWinding = winding;
        }
        vkCmdDrawIndexed(commandBuffer_, part.indexCount, part.instanceCount, part.firstIndex,
                         part.vertexOffset, part.firstInstance);
        ++profiler_.current.meshDraws;
        if (part.topology == PrimitiveTopology::Triangles)
            profiler_.current.triangles += uint64_t(part.indexCount / 3) * part.instanceCount;
    }
}

void VulkanRenderer::recordDepth(std::span<const DrawItem> draws, DepthPass type,
                                 std::span<const glm::mat4> projections)
{
    const bool camera = type == DepthPass::Camera;
    const bool sun = type == DepthPass::Directional;
    const bool point = type == DepthPass::Point, spot = type == DepthPass::Spot;
    const auto extent = camera ? halfExtent_ : (point || spot) ? pointShadowExtent : shadowExtent;
    const uint32_t layers = camera ? 1u : static_cast<uint32_t>(projections.size());
    VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    barrier.dstStageMask =
        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = camera  ? aoDepth_.handle
                    : spot  ? spotShadowMap_.handle
                    : point ? pointShadowMap_.handle
                            : shadowMap_.handle;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, layers};
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(commandBuffer_, &dependency);

    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    depth.clearValue.depthStencil = {camera ? 0.0f : 1.0f, 0};
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea.extent = extent;
    rendering.layerCount = 1;
    rendering.pDepthAttachment = &depth;
    const VkViewport viewport{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, extent};
    vkCmdSetViewport(commandBuffer_, 0, 1, &viewport);
    vkCmdSetScissor(commandBuffer_, 0, 1, &scissor);
    vkCmdSetDepthCompareOp(commandBuffer_, camera ? VK_COMPARE_OP_GREATER : VK_COMPARE_OP_LESS);
    std::vector<DrawItem> visibleCasters;
    for (uint32_t layer = 0; layer < layers; ++layer)
    {
        // The opaque list is already camera-culled. Shadows need per-light culling.
        auto visible = draws;
        int depthView = cameraDepthView;
        depth.imageView = aoDepth_.view;
        if (!camera)
        {
            visibleCasters.clear();
            DrawCuller lightCull{projections[layer]};
            if (sun)
                lightCull.casterPlanes = sunCasterPlanes_[layer];
            for (const auto& caster : draws)
                if (lightCull.visible(*caster.instance->source, *caster.part))
                    visibleCasters.push_back(caster);
            visible = visibleCasters;
            depth.imageView = spot    ? spotShadowMap_.view
                              : point ? pointShadowFaces_[layer]
                                      : shadowLayers_[layer];
            depthView = spot ? spotShadowView : point ? int(layer) : -1 - int(layer);
        }
        vkCmdBeginRendering(commandBuffer_, &rendering);
        recordGeometry(visible, PipelineType::Depth, depthView,
                       sun ? opaqueSunDepth_ : VK_NULL_HANDLE);
        vkCmdEndRendering(commandBuffer_);
    }

    barrier.oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    barrier.newLayout = camera ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                               : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    barrier.srcStageMask =
        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    vkCmdPipelineBarrier2(commandBuffer_, &dependency);
}

void VulkanRenderer::recordPicking(const FrameDraws& draws)
{
    // Single-sample visibility, independent of the scene's MSAA and depth buffer.
    VkRenderingAttachmentInfo ids{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    ids.imageView = objectIds_.view;
    ids.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ids.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; // Zero is background.
    ids.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageView = pickingDepth_.view;
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.clearValue.depthStencil.depth = 0.0f;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea.extent = sceneExtent_;
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &ids;
    rendering.pDepthAttachment = &depth;
    // Without an outline only the clicked pixel needs rasterization.
    if (!draws.selectedId && draws.pickPixel)
    {
        rendering.renderArea = {*draws.pickPixel, {1, 1}};
        vkCmdSetScissor(commandBuffer_, 0, 1, &rendering.renderArea);
    }
    vkCmdBeginRendering(commandBuffer_, &rendering);
    recordGeometry(draws.opaque, PipelineType::Picking);
    recordGeometry(draws.transmissive, PipelineType::Picking);
    recordGeometry(draws.blended, PipelineType::Picking);
    vkCmdEndRendering(commandBuffer_);
}

void VulkanRenderer::recordPickCopy(VkOffset2D pixel)
{
    VkImageMemoryBarrier2 image{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    image.image = objectIds_.handle;
    image.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    image.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    image.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    image.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT |
                         VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    image.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    image.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    image.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    image.srcQueueFamilyIndex = image.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &image;
    vkCmdPipelineBarrier2(commandBuffer_, &dependency);

    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageOffset = {pixel.x, pixel.y, 0};
    copy.imageExtent = {1, 1, 1};
    vkCmdCopyImageToBuffer(commandBuffer_, objectIds_.handle, image.newLayout, pickReadback_.handle,
                           1, &copy);

    VkBufferMemoryBarrier2 buffer{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
    buffer.buffer = pickReadback_.handle;
    buffer.size = sizeof(uint32_t);
    buffer.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    buffer.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    buffer.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    buffer.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    buffer.srcQueueFamilyIndex = buffer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    dependency.imageMemoryBarrierCount = 0;
    dependency.bufferMemoryBarrierCount = 1;
    dependency.pBufferMemoryBarriers = &buffer;
    vkCmdPipelineBarrier2(commandBuffer_, &dependency);
}

std::optional<uint32_t> VulkanRenderer::takePickResult()
{
    if (!std::exchange(pickPending_, false))
        return {};
    // The editor consumes the result before mutating the next frame's scene.
    check(vkWaitForFences(device_, 1, &frameFence_, VK_TRUE, UINT64_MAX), "Wait for picking");
    void* mapped;
    check(vkMapMemory(device_, pickReadback_.memory, 0, sizeof(uint32_t), 0, &mapped),
          "Map picking result");
    uint32_t id;
    std::memcpy(&id, mapped, sizeof(id));
    vkUnmapMemory(device_, pickReadback_.memory);
    return id;
}

void VulkanRenderer::updateColorLut()
{
    if (colorLut_.handle && lutWhiteBalance_ == settings.whiteBalance)
        return;

    constexpr auto size = ColorGrading::lutSize;
    const auto lut = ColorGrading::makeLut(settings.whiteBalance);
    auto image = uploadImage(lut.data(), {size, size}, hdrFormat, lut.size() * sizeof(uint64_t),
                             1, commandBuffer_, frameFence_, {}, size);
    writeSampledImage(postprocessSet_, 4, image.view, clampSampler_);
    destroyImage(colorLut_);
    colorLut_ = image;
    lutWhiteBalance_ = settings.whiteBalance;
}

void VulkanRenderer::createExposureMeter()
{
    meteringPipeline_ =
        createComputePipeline(device_, postprocessPipelineLayout_, "metering.compute.spv");
    exposureReadback_ =
        createBuffer(exposureReadbackBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    check(vkMapMemory(device_, exposureReadback_.memory, 0, exposureReadbackBytes, 0,
                      &exposureMapped_), "Map exposure readback");
    const VkDescriptorBufferInfo buffer{exposureReadback_.handle, 0, exposureReadbackBytes};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = postprocessSet_;
    write.dstBinding = 5;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    write.pBufferInfo = &buffer;
    vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
}

void VulkanRenderer::updateExposure(bool enabled)
{
    const bool sampleReady = std::exchange(exposurePending_, false);
    if (!enabled)
    {
        exposure_.reset();
        return;
    }
    if (!sampleReady)
        return;

    // The frame fence has completed. Finish the reduction without another GPU wait.
    std::array<glm::vec2, meteringGroups> partials;
    std::memcpy(partials.data(), exposureMapped_, exposureReadbackBytes);
    glm::dvec2 total(0.0);
    for (const auto& partial : partials)
        total += glm::dvec2(partial);
    if (total.y > 0.0)
        exposure_.meter(static_cast<float>(total.x / total.y), glfwGetTime());
}

void VulkanRenderer::recordExposureMeter()
{
    vkCmdBindPipeline(commandBuffer_, VK_PIPELINE_BIND_POINT_COMPUTE, meteringPipeline_);
    vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_COMPUTE,
                            postprocessPipelineLayout_, 0, 1, &postprocessSet_, 0, nullptr);
    vkCmdDispatch(commandBuffer_, meteringGroups, 1, 1);

    VkBufferMemoryBarrier2 readback{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
    readback.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    readback.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    readback.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    readback.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    readback.srcQueueFamilyIndex = readback.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    readback.buffer = exposureReadback_.handle;
    readback.size = exposureReadbackBytes;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.bufferMemoryBarrierCount = 1;
    dependency.pBufferMemoryBarriers = &readback;
    vkCmdPipelineBarrier2(commandBuffer_, &dependency);
}

void VulkanRenderer::recordFilter(const ScreenFilter& filter, glm::vec4 parameters)
{
    const VkViewport viewport{0.0f, 0.0f, float(halfExtent_.width), float(halfExtent_.height),
                              0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, halfExtent_};
    vkCmdSetViewport(commandBuffer_, 0, 1, &viewport);
    vkCmdSetScissor(commandBuffer_, 0, 1, &scissor);
    vkCmdBindPipeline(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, filter.pipeline);
    const glm::vec2 texel{1.0f / float(halfExtent_.width), 1.0f / float(halfExtent_.height)};
    // The first pass produces image 0. Blur horizontally into 1, then vertically back into 0.
    const std::array filters{parameters, glm::vec4(texel.x, 0, 0, 0), glm::vec4(0, texel.y, 0, 0)};
    for (uint32_t pass = 0; pass < filters.size(); ++pass)
    {
        const auto& target = filter.images[pass % 2];
        VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        barrier.oldLayout =
            pass < 2 ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = target.handle;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependency.imageMemoryBarrierCount = 1;
        dependency.pImageMemoryBarriers = &barrier;
        vkCmdPipelineBarrier2(commandBuffer_, &dependency);

        VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        color.imageView = target.view;
        color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
        rendering.renderArea.extent = halfExtent_;
        rendering.layerCount = 1;
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachments = &color;
        vkCmdBeginRendering(commandBuffer_, &rendering);
        vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                filterPipelineLayout_, 0, 1, &filter.sets[pass], 0, nullptr);
        vkCmdPushConstants(commandBuffer_, filterPipelineLayout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(glm::vec4), &filters[pass]);
        vkCmdDraw(commandBuffer_, 3, 1, 0, 0);
        vkCmdEndRendering(commandBuffer_);

        barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        vkCmdPipelineBarrier2(commandBuffer_, &dependency);
    }
}

void VulkanRenderer::recordTransmissionBackground()
{
    const uint32_t mipLevels = std::bit_width(std::max(sceneExtent_.width, sceneExtent_.height));
    if (!transmissionBackground_.handle)
    {
        transmissionBackground_ =
            createImage(sceneExtent_, hdrFormat,
                        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                            VK_IMAGE_USAGE_SAMPLED_BIT,
                        VK_IMAGE_ASPECT_COLOR_BIT, mipLevels);
        writeSampledImage(transmissionSets_[1], 0, transmissionBackground_.view,
                          transmissionSampler_);
    }

    VkImageMemoryBarrier2 source{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    source.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    source.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    source.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    source.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    source.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    source.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    source.srcQueueFamilyIndex = source.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    source.image = hdrColor_.handle;
    source.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    auto target = source;
    target.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    target.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    target.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    target.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    target.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    target.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    target.image = transmissionBackground_.handle;
    target.subresourceRange.levelCount = mipLevels;
    const std::array copyBarriers{source, target};
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.imageMemoryBarrierCount = static_cast<uint32_t>(copyBarriers.size());
    dependency.pImageMemoryBarriers = copyBarriers.data();
    vkCmdPipelineBarrier2(commandBuffer_, &dependency);
    const VkImageSubresourceLayers layer{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    const VkImageCopy copy{layer, {}, layer, {}, {sceneExtent_.width, sceneExtent_.height, 1}};
    vkCmdCopyImage(commandBuffer_, hdrColor_.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   transmissionBackground_.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    generateMipmaps(transmissionBackground_, sceneExtent_, 1, mipLevels, commandBuffer_);

    source.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    source.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    source.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    source.dstAccessMask =
        VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    std::swap(source.oldLayout, source.newLayout);
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &source;
    vkCmdPipelineBarrier2(commandBuffer_, &dependency);
}

void VulkanRenderer::record(uint32_t imageIndex, const FrameDraws& draws, VkRect2D region,
                            bool bloom, bool meterExposure, glm::vec4 aoProjection,
                            const ShadowUpdates& shadows,
                            const std::function<void(VkCommandBuffer)>& overlay)
{
    const bool hasTransmission = draws.needsTransmissionBackground;
    const bool picking = draws.needsPicking();
    check(vkResetCommandBuffer(commandBuffer_, 0), "Reset command buffer");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(commandBuffer_, &begin), "Begin command buffer");
    profiler_.beginGpu(commandBuffer_);

    if (!shadows.sun.empty())
    {
        recordDepth(draws.shadowCasters, DepthPass::Directional, shadows.sun);
        profiler_.endPass(commandBuffer_, "Sun shadows");
    }
    if (!shadows.local.empty())
    {
        recordDepth(draws.shadowCasters, shadows.localType, shadows.local);
        profiler_.endPass(commandBuffer_, "Local shadows");
    }
    // A zero projection disables both the depth and filter passes.
    const bool ssao = aoProjection.w > 0.0f;
    if (ssao)
    {
        recordDepth(draws.opaque, DepthPass::Camera);
        profiler_.endPass(commandBuffer_, "Depth");
        recordFilter(ssao_, aoProjection);
        profiler_.endPass(commandBuffer_, "SSAO");
    }

    VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    // Discard old HDR contents after the preceding postprocess sampling has finished.
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = hdrColor_.handle;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    // HDR and depth images are shared safely with one frame submission in flight.
    VkImageMemoryBarrier2 depthBarrier = barrier;
    depthBarrier.image = depth_.handle;
    depthBarrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depthBarrier.srcStageMask =
        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    depthBarrier.srcAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    depthBarrier.dstStageMask = depthBarrier.srcStageMask;
    depthBarrier.dstAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                 VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    depthBarrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    VkImageMemoryBarrier2 msaaBarrier = barrier;
    msaaBarrier.image = msaaColor_.handle;
    msaaBarrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    msaaBarrier.srcAccessMask =
        VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    auto idBarrier = barrier;
    idBarrier.image = objectIds_.handle;
    if (!picking)
    {
        // Keep the integer texture descriptor valid even when the outline is disabled.
        idBarrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        idBarrier.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        idBarrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    }
    std::array<VkImageMemoryBarrier2, 5> barriers{barrier, depthBarrier, idBarrier};
    uint32_t barrierCount = 3;
    if (msaaColor_.handle)
        barriers[barrierCount++] = msaaBarrier;
    if (picking)
    {
        auto pickDepthBarrier = depthBarrier;
        pickDepthBarrier.image = pickingDepth_.handle;
        barriers[barrierCount++] = pickDepthBarrier;
    }
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.imageMemoryBarrierCount = barrierCount;
    dependency.pImageMemoryBarriers = barriers.data();
    vkCmdPipelineBarrier2(commandBuffer_, &dependency);

    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    color.imageView = msaaColor_.view ? msaaColor_.view : hdrColor_.view;
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.clearValue.color = {{0.0f, 0.0f, 0.0f, 1.0f}};
    if (sceneSamples_ != VK_SAMPLE_COUNT_1_BIT)
    {
        color.storeOp =
            hasTransmission ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
        color.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
        color.resolveImageView = hdrColor_.view;
        color.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }
    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageView = depth_.view;
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp = hasTransmission ? VK_ATTACHMENT_STORE_OP_STORE
                                    : VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth.clearValue.depthStencil = {0.0f, 0};
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea.extent = sceneExtent_;
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &color;
    rendering.pDepthAttachment = &depth;
    vkCmdBeginRendering(commandBuffer_, &rendering);
    const VkViewport viewport{
        0.0f, 0.0f, static_cast<float>(sceneExtent_.width), static_cast<float>(sceneExtent_.height),
        0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, sceneExtent_};
    vkCmdSetViewport(commandBuffer_, 0, 1, &viewport);
    vkCmdSetScissor(commandBuffer_, 0, 1, &scissor);
    // Bind valid fallback textures even when a shader branch skips sampling.
    const std::array screenSets{transmissionSets_[0], ssao ? ssao_.sets[1] : transmissionSets_[0]};
    vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout_, 2, 2,
                            screenSets.data(), 0, nullptr);
    recordGeometry(draws.opaque, PipelineType::Mesh);
    const bool transparent = hasTransmission || !draws.blended.empty();
    if (transparent)
        profiler_.endPass(commandBuffer_, "Opaque");
    if (hasTransmission)
    {
        vkCmdEndRendering(commandBuffer_);
        recordTransmissionBackground();

        // Preserve the per-sample color and depth when reopening the HDR pass.
        VkMemoryBarrier2 resume{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        resume.srcStageMask = resume.dstStageMask =
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT |
            VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
            VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
        resume.srcAccessMask =
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        resume.dstAccessMask = resume.srcAccessMask | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT |
                               VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
        VkDependencyInfo resumeRendering{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        resumeRendering.memoryBarrierCount = 1;
        resumeRendering.pMemoryBarriers = &resume;
        vkCmdPipelineBarrier2(commandBuffer_, &resumeRendering);
        color.loadOp = depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        if (sceneSamples_ != VK_SAMPLE_COUNT_1_BIT)
            color.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depth.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        vkCmdBeginRendering(commandBuffer_, &rendering);
        vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout_, 2,
                                1, &transmissionSets_[1], 0, nullptr);
        recordGeometry(draws.transmissive, PipelineType::Mesh);
    }
    recordGeometry(draws.blended, PipelineType::Transparent);
    vkCmdEndRendering(commandBuffer_);
    profiler_.endPass(commandBuffer_, transparent ? "Transparent" : "Opaque");

    if (picking)
    {
        recordPicking(draws);
        profiler_.endPass(commandBuffer_, "Picking");
    }

    // Make the completed HDR scene readable, and acquire the swapchain color attachment.
    barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    VkImageMemoryBarrier2 swapchainBarrier = barrier;
    swapchainBarrier.image = images_[imageIndex];
    swapchainBarrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    swapchainBarrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    swapchainBarrier.srcAccessMask = 0;
    swapchainBarrier.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    swapchainBarrier.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    idBarrier = barrier;
    idBarrier.image = objectIds_.handle;
    if (meterExposure)
        barrier.dstStageMask |= VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    const std::array postprocessBarriers{barrier, swapchainBarrier, idBarrier};
    dependency.imageMemoryBarrierCount = picking ? 3 : 2;
    dependency.pImageMemoryBarriers = postprocessBarriers.data();
    vkCmdPipelineBarrier2(commandBuffer_, &dependency);

    if (meterExposure)
    {
        recordExposureMeter();
        profiler_.endPass(commandBuffer_, "Metering");
    }
    if (bloom)
    {
        recordFilter(bloom_, {0, 0, settings.bloomThreshold, 1});
        profiler_.endPass(commandBuffer_, "Bloom");
    }
    const VkViewport output{float(region.offset.x),
                            float(region.offset.y),
                            float(region.extent.width),
                            float(region.extent.height),
                            0.0f,
                            1.0f};
    vkCmdSetViewport(commandBuffer_, 0, 1, &output);
    vkCmdSetScissor(commandBuffer_, 0, 1, &region);
    color.imageView = views_[imageIndex];
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.clearValue.color = {{0.0f, 0.0f, 0.0f, 1.0f}};
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.resolveMode = VK_RESOLVE_MODE_NONE;
    color.resolveImageView = VK_NULL_HANDLE;
    color.resolveImageLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    rendering.pDepthAttachment = nullptr;
    rendering.renderArea.extent = extent_;
    vkCmdBeginRendering(commandBuffer_, &rendering);
    vkCmdBindPipeline(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, postprocessPipeline_);
    vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            postprocessPipelineLayout_, 0, 1, &postprocessSet_, 0, nullptr);
    vkCmdDraw(commandBuffer_, 3, 1, 0, 0);
    if (overlay)
    {
        profiler_.endPass(commandBuffer_, "Post-process");
        overlay(commandBuffer_);
    }
    vkCmdEndRendering(commandBuffer_);

    if (draws.pickPixel)
        recordPickCopy(*draws.pickPixel);

    barrier = swapchainBarrier;
    barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_NONE;
    barrier.dstAccessMask = VK_ACCESS_2_NONE;
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(commandBuffer_, &dependency);
    profiler_.endPass(commandBuffer_, overlay ? "Editor UI" : "Post-process");
    check(vkEndCommandBuffer(commandBuffer_), "End command buffer");
}

void VulkanRenderer::draw(std::span<const ModelInstance> instances, const glm::mat4& view,
                          const glm::vec3& cameraPosition, float nearPlane, VkRect2D viewport,
                          const std::function<void(VkCommandBuffer)>& overlay,
                          std::optional<VkOffset2D> pickPixel)
{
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
    check(vkWaitForFences(device_, 1, &frameFence_, VK_TRUE, UINT64_MAX), "Wait for frame");
    const double prepareStart = glfwGetTime();
    profiler_.collect(device_);
    auto& profile = profiler_.current;
    profile.fenceMs = (prepareStart - waitStart) * 1000.0;
    updateColorLut();
    const bool meterExposure = settings.exposure.automatic && !instances.empty();
    updateExposure(meterExposure);
    if (meterExposure && !exposureMapped_)
        createExposureMeter();
    viewport.offset.x = std::clamp(viewport.offset.x, 0, int32_t(extent_.width - 1));
    viewport.offset.y = std::clamp(viewport.offset.y, 0, int32_t(extent_.height - 1));
    viewport.extent.width =
        std::clamp(viewport.extent.width, 1u, extent_.width - uint32_t(viewport.offset.x));
    viewport.extent.height =
        std::clamp(viewport.extent.height, 1u, extent_.height - uint32_t(viewport.offset.y));
    const auto samples = settings.msaa ? msaaSamples_ : VK_SAMPLE_COUNT_1_BIT;
    if (!hdrColor_.view || samples != sceneSamples_ ||
        viewport.extent.width != sceneExtent_.width ||
        viewport.extent.height != sceneExtent_.height)
        createRenderTargets(viewport.extent, samples);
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
        drawInstances.push_back({&instance, static_cast<uint32_t>(drawInstances.size() + 1),
                                 joints.empty() ? 0 : static_cast<uint32_t>(jointCount),
                                 weights.empty() ? 0 : static_cast<uint32_t>(morphCount),
                                 static_cast<uint32_t>(materialCount - 1), joints, weights,
                                 materials});
        jointCount += joints.size();
        morphCount += weights.size();
        materialCount += scene.gpuMaterialCount;
    }
    uploadPose(drawInstances, jointCount, morphCount, materialCount);
    uint32_t imageIndex;
    const double acquireStart = glfwGetTime();
    VkResult result = vkAcquireNextImageKHR(device_, swapchain_, UINT64_MAX, acquired_,
                                            VK_NULL_HANDLE, &imageIndex);
    profile.acquireMs = (glfwGetTime() - acquireStart) * 1000.0;
    if (result == VK_ERROR_OUT_OF_DATE_KHR)
    {
        createSwapchain();
        return;
    }
    const bool suboptimal = result == VK_SUBOPTIMAL_KHR;
    if (!suboptimal)
        check(result, "Acquire swapchain image");
    const glm::vec3 limit(instances.empty() ? 0.0f : std::numeric_limits<float>::max());
    ModelBounds sceneBounds{limit, -limit};
    for (const auto& instance : instances)
    {
        const auto& bounds = instance.pose ? instance.pose->bounds : instance.model.bounds;
        includeBounds(sceneBounds, bounds, instance.transform);
    }
    const auto boundsCenter = (sceneBounds.minimum + sceneBounds.maximum) * 0.5f;
    const auto boundsExtent = sceneBounds.maximum - boundsCenter;
    const float boundsRadius = std::max(glm::length(boundsExtent), 0.001f);
    const float cameraFar =
        glm::distance(cameraPosition, boundsCenter) + 2.0f * boundsRadius + 10.0f;
    // Swap the perspective limits to map the near plane to 1 and the far plane to 0.
    auto projection =
        glm::perspective(glm::radians(settings.verticalFovDegrees),
                         float(viewport.extent.width) / float(viewport.extent.height), cameraFar,
                         nearPlane);
    projection[1][1] *= -1.0f;
    SceneData scene{projection * view, glm::vec4(cameraPosition, 1.0f)};
    // Rotate the Sun into the world, and rotate lookup directions back into the environment.
    const float yaw = glm::radians(std::remainder(settings.environmentRotationDegrees, 360.0f));
    const auto environmentToWorld = glm::rotate(glm::mat4(1.0f), yaw, glm::vec3(0, 1, 0));
    scene.worldToEnvironment = glm::transpose(environmentToWorld);
    auto& count = scene.renderOptions.x;
    constexpr float referenceExposure = Exposure::referenceExposure;
    int localIndex = -1;
    float dominantIntensity = settings.sunIntensity;
    bool dominantCastsShadows = true;
    LightData dominant;
    if (settings.sunIntensity > 0.0f)
    {
        const auto direction = glm::mat3(environmentToWorld) * settings.sunDirection;
        dominant = {glm::vec4(0.0f),
                    glm::vec4(settings.sunColor, dominantIntensity * referenceExposure),
                    glm::vec4(glm::normalize(direction),
                              static_cast<float>(PunctualLightType::Directional)),
                    glm::vec4(0.0f)};
    }
    for (const auto& instance : instances)
    {
        for (const auto& light : instance.model.scene->lights)
        {
            const bool directional = light.type == PunctualLightType::Directional;
            const float intensity = light.intensity * light.intensityScale;
            if (!std::isfinite(intensity) || intensity <= 0.0f ||
                (directional ? intensity <= dominantIntensity : count == scene.lights.size()) ||
                !instance.nodeVisible(light.node))
                continue;
            const auto world = instance.nodeTransform(light.node);
            glm::vec3 direction(0.0f);
            if (light.type != PunctualLightType::Point)
            {
                direction = glm::vec3(world * glm::vec4(light.localDirection, 0.0f));
                const float length = glm::length(direction);
                if (!std::isfinite(length) || length == 0.0f)
                    continue;
                direction /= length;
            }
            const LightData packed{glm::vec4(glm::vec3(world[3]), light.range),
                                   glm::vec4(light.color, intensity * referenceExposure),
                                   glm::vec4(direction, static_cast<float>(light.type)),
                                   glm::vec4(light.coneCosines, light.distanceDecay, 0.0f)};
            if (directional)
            {
                dominant = packed;
                dominantIntensity = intensity;
                dominantCastsShadows = light.castsShadows;
                continue;
            }
            if (light.castsShadows && localIndex < 0)
                localIndex = static_cast<int>(count);
            scene.lights[count++] = packed;
        }
    }
    int directionalIndex = -1;
    if (dominantIntensity > 0.0f)
    {
        // As in Filament's default mode, only the dominant directional light illuminates the scene.
        if (count == scene.lights.size())
            --count;
        directionalIndex = static_cast<int>(count);
        if (localIndex == directionalIndex)
            localIndex = -1;
        scene.lights[count++] = dominant;
    }
    const float exposure = exposure_.multiplier(settings.exposure);
    const float environment = settings.environmentIntensity * referenceExposure;
    scene.lighting = {settings.diffuseIbl ? environment * settings.diffuseIblStrength : 0.0f,
                      exposure,
                      settings.specularIbl ? environment * settings.specularIblStrength : 0.0f,
                      settings.bloom ? settings.bloomStrength : 0.0f};
    ShadowUpdates shadowUpdates;
    const bool directionalShadow = settings.shadows && directionalIndex >= 0 &&
                                   dominantCastsShadows && !instances.empty();
    const int shadowIndex = settings.shadows ? localIndex : -1;
    scene.shadowParams = {directionalShadow ? float(directionalIndex) : -1.0f,
                          settings.shadowNormalBias,
                          settings.shadowPcf ? settings.shadowFilterRadius : 0.0f, 0.0f};
    if (directionalShadow || shadowIndex >= 0)
        updateShadowCasters(instances);
    if (directionalShadow)
    {
        auto planes = fitDirectionalCascades(scene, view, projection, nearPlane, boundsCenter,
                                             boundsExtent, settings, directionalIndex);
        const auto cascades = std::span<const glm::mat4>(scene.directionalViewProjections)
                                  .first(scene.renderOptions.z);
        // The camera silhouette can move even when the snapped projection stays unchanged.
        if (!std::ranges::equal(cachedSunShadows_, cascades) || sunCasterPlanes_ != planes)
        {
            cachedSunShadows_.assign(cascades.begin(), cascades.end());
            sunCasterPlanes_ = std::move(planes);
            shadowUpdates.sun = cascades;
        }
    }
    scene.localShadowParams = {float(shadowIndex), settings.shadowBias, 0.0f, 0.0f};
    if (shadowIndex >= 0)
    {
        const auto& light = scene.lights[shadowIndex];
        const glm::vec3 position(light.positionRange);
        const float range = light.positionRange.w;
        // Unlimited lights still need a finite shadow volume that covers the scene.
        const float shadowRange =
            range > 0.0f ? range : glm::distance(position, boundsCenter) + boundsRadius;
        const float far = std::max(shadowRange, 0.01f);
        const float near = std::min(0.05f, far * 0.01f);
        // Wide spot cones use the cube map to avoid a nearly singular perspective projection.
        const bool spot = light.directionType.w == static_cast<float>(PunctualLightType::Spot) &&
                          light.cone.y >= glm::cos(glm::radians(maxSpotShadowAngle));
        const float angle = spot ? std::max(glm::acos(light.cone.y), glm::radians(0.1f)) : 0.0f;
        scene.localShadowProjection = {spot ? 1.0f : 0.0f, glm::tan(angle), far, 0.0f};
        if (spot)
        {
            auto clip = glm::perspective(2.0f * angle, 1.0f, near, far);
            clip[1][1] *= -1.0f;
            const glm::vec3 direction(light.directionType);
            const glm::vec3 up = std::abs(direction.y) > 0.99f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);
            scene.spotViewProjection = clip * glm::lookAt(position, position + direction, up);
        }
        const auto type = spot ? DepthPass::Spot : DepthPass::Point;
        const LocalShadowKey key{type, glm::vec4(position, far),
                                 spot ? scene.spotViewProjection : glm::mat4(1.0f)};
        if (cachedLocalShadow_ != key)
        {
            cachedLocalShadow_ = key;
            shadowUpdates.localType = type;
            if (spot)
                shadowUpdates.local = {&scene.spotViewProjection, 1};
            else
            {
                // Vulkan cube face order: +X, -X, +Y, -Y, +Z, -Z. Keep projection Y as-is.
                const auto clip = glm::perspective(glm::radians(90.0f), 1.0f, near, far);
                const std::array<glm::vec3, 6> directions{
                    {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}};
                const std::array<glm::vec3, 6> up{
                    {{0, -1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}, {0, -1, 0}, {0, -1, 0}}};
                for (size_t face = 0; face < directions.size(); ++face)
                    scene.pointViewProjections[face] =
                        clip *
                        glm::lookAt(position, position + directions[face], up[face]);
                shadowUpdates.local = scene.pointViewProjections;
            }
        }
    }
    const bool updateShadows = !shadowUpdates.sun.empty() || !shadowUpdates.local.empty();
    const bool bloom = scene.lighting.w > 0.0f;
    double recordStart;
    {
        // The draw lists borrow models that the importer can append to on another thread.
        std::lock_guard lock(modelsMutex_);
        auto draws = collectDraws(drawInstances, view, scene.viewProjection, updateShadows);
        profile.visible = static_cast<uint32_t>(draws.opaque.size() + draws.transmissive.size() +
                                                draws.blended.size());
        profile.culled = draws.culled;
        const bool ssao = settings.ssao && !draws.opaque.empty();
        if ((updateShadows || ssao) && !depthPipelines_.front())
            createPipeline(PipelineType::Depth);
        glm::vec4 aoProjection(0.0f);
        if (ssao)
        {
            prepareSsao();
            // Inverse focal lengths and the two coefficients for linearizing Vulkan depth.
            aoProjection = {1.0f / projection[0][0], -1.0f / projection[1][1], projection[2][2],
                            projection[3][2]};
        }
        scene.renderOptions.w = ssao;
        if (pickPixel && uint32_t(pickPixel->x) < sceneExtent_.width &&
            uint32_t(pickPixel->y) < sceneExtent_.height)
            draws.pickPixel = pickPixel;
        if (draws.needsPicking())
            preparePicking(draws);
        scene.renderOptions.y = draws.selectedId;
        preparePostprocess(bloom);
        // The frame fence has completed; no GPU submission is reading this coherent memory.
        std::memcpy(sceneMapped_, &scene, sizeof(scene));
        recordStart = glfwGetTime();
        profile.prepareMs = (recordStart - prepareStart) * 1000.0 - profile.acquireMs;
        record(imageIndex, draws, viewport, bloom, meterExposure, aoProjection, shadowUpdates,
               overlay);
        pickPending_ = draws.pickPixel.has_value();
    }
    const double submitStart = glfwGetTime();
    profile.recordMs = (submitStart - recordStart) * 1000.0;
    // Reset only after successful acquire, otherwise OUT_OF_DATE would leave an unsignaled fence.
    check(vkResetFences(device_, 1, &frameFence_), "Reset frame fence");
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
        check(vkQueueSubmit2(graphicsQueue_, 1, &submit, frameFence_), "Submit frame");
        const double presentStart = glfwGetTime();
        profile.submitMs = (presentStart - submitStart) * 1000.0;
        exposurePending_ = meterExposure;
        result = vkQueuePresentKHR(presentQueue_, &present);
        profile.presentMs = (glfwGetTime() - presentStart) * 1000.0;
    }
    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR || suboptimal)
    {
        // Defer recreation until drawable dimensions are available on the next frame.
        resized_ = true;
        if (result != VK_ERROR_OUT_OF_DATE_KHR && result != VK_SUBOPTIMAL_KHR)
            check(result, "Present frame");
    }
    else
        check(result, "Present frame");
}

void VulkanRenderer::destroyRenderTargets()
{
    destroyImage(depth_);
    destroyImage(aoDepth_);
    for (auto& image : ssao_.images)
        destroyImage(image);
    destroyImage(hdrColor_);
    destroyImage(transmissionBackground_);
    destroyImage(msaaColor_);
    destroyImage(objectIds_);
    destroyImage(pickingDepth_);
    for (auto& image : bloom_.images)
        destroyImage(image);
    boundBloomView_ = VK_NULL_HANDLE;
}

void VulkanRenderer::destroySwapchain()
{
    destroyRenderTargets();
    for (auto semaphore : rendered_)
        vkDestroySemaphore(device_, semaphore, nullptr);
    for (auto view : views_)
        vkDestroyImageView(device_, view, nullptr);
    rendered_.clear();
    views_.clear();
    images_.clear();
    vkDestroySwapchainKHR(device_, swapchain_, nullptr);
    swapchain_ = VK_NULL_HANDLE;
}

void VulkanRenderer::destroy()
{
    if (device_)
    {
        vkDeviceWaitIdle(device_);
        profiler_.destroy(device_);
        for (auto& model : models_)
            destroyModel(model);
        destroyPipelines(meshPipelines_);
        destroyPipelines(standardPipelines_);
        destroyPipelines(maskedPipelines_);
        destroyPipelines(transparentPipelines_);
        destroyPipelines(depthPipelines_);
        vkDestroyPipeline(device_, opaqueSunDepth_, nullptr);
        destroyPipelines(pickingPipelines_);
        vkDestroyPipeline(device_, bloom_.pipeline, nullptr);
        vkDestroyPipeline(device_, ssao_.pipeline, nullptr);
        vkDestroyPipeline(device_, postprocessPipeline_, nullptr);
        vkDestroyPipeline(device_, meteringPipeline_, nullptr);
        vkDestroyPipelineLayout(device_, pipelineLayout_, nullptr);
        vkDestroyPipelineLayout(device_, filterPipelineLayout_, nullptr);
        vkDestroyPipelineLayout(device_, postprocessPipelineLayout_, nullptr);
        vkDestroyDescriptorPool(device_, descriptorPool_, nullptr);
        vkDestroyDescriptorSetLayout(device_, descriptorLayout_, nullptr);
        vkDestroyDescriptorSetLayout(device_, jointLayout_, nullptr);
        vkDestroyDescriptorSetLayout(device_, filterDescriptorLayout_, nullptr);
        vkDestroyDescriptorSetLayout(device_, postprocessDescriptorLayout_, nullptr);
        if (sceneMapped_)
            vkUnmapMemory(device_, sceneBuffer_.memory);
        sceneMapped_ = nullptr;
        destroyBuffer(sceneBuffer_);
        if (exposureMapped_)
            vkUnmapMemory(device_, exposureReadback_.memory);
        destroyBuffer(exposureReadback_);
        destroyBuffer(pickReadback_);
        destroyBuffer(jointBuffer_);
        destroyBuffer(morphWeightBuffer_);
        destroyBuffer(materialBuffer_);
        destroyBuffer(emptyGeometryBuffer_);
        vkDestroySampler(device_, sampler_, nullptr);
        vkDestroySampler(device_, shadowSampler_, nullptr);
        for (auto view : shadowLayers_)
            vkDestroyImageView(device_, view, nullptr);
        destroyImage(shadowMap_);
        for (auto view : pointShadowFaces_)
            vkDestroyImageView(device_, view, nullptr);
        destroyImage(pointShadowMap_);
        destroyImage(spotShadowMap_);
        vkDestroySampler(device_, environmentSampler_, nullptr);
        vkDestroySampler(device_, clampSampler_, nullptr);
        vkDestroySampler(device_, transmissionSampler_, nullptr);
        destroyImage(environment_);
        destroyBuffer(irradiance_);
        destroyImage(prefilteredEnvironment_);
        destroyImage(prefilteredSheen_);
        destroyImage(brdfLut_);
        destroyImage(colorLut_);
        destroySwapchain();
        vkDestroyFence(device_, frameFence_, nullptr);
        vkDestroySemaphore(device_, acquired_, nullptr);
        vkDestroyCommandPool(device_, commandPool_, nullptr);
        vkDestroyDevice(device_, nullptr);
    }
    if (surface_)
        vkDestroySurfaceKHR(instance_, surface_, nullptr);
    if (messenger_)
    {
        auto destroyMessenger = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance_, "vkDestroyDebugUtilsMessengerEXT"));
        destroyMessenger(instance_, messenger_, nullptr);
    }
    if (instance_)
        vkDestroyInstance(instance_, nullptr);
}
