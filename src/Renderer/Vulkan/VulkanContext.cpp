#include "VulkanContext.h"
#include "Renderer/ShaderTypes.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <vector>

namespace
{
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

void VulkanContext::initialize(GLFWwindow* window)
{
    if (!glfwVulkanSupported())
        throw std::runtime_error("Vulkan loader or driver is unavailable.");
    createInstance();
    checkVk(glfwCreateWindowSurface(instance, window, nullptr, &surface), "Create surface");
    createDevice();
    allocator.initialize(instance, physicalDevice, device, memoryBudget_);
}

void VulkanContext::createInstance()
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
    checkVk(vkEnumerateInstanceLayerProperties(&layerCount, nullptr), "Enumerate instance layers");
    std::vector<VkLayerProperties> layers(layerCount);
    checkVk(vkEnumerateInstanceLayerProperties(&layerCount, layers.data()),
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
    checkVk(vkCreateInstance(&info, nullptr, &instance), "Create Vulkan 1.3 instance");
#ifndef NDEBUG
    auto createMessenger = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
        vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
    if (!createMessenger)
        throw std::runtime_error("Debug utils extension is unavailable");
    checkVk(createMessenger(instance, &debug, nullptr, &messenger), "Create debug messenger");
#endif
}

void VulkanContext::createDevice()
{
    constexpr uint32_t samplers = materialSamplerCount + screenSamplerCount + 1; // Transmission.
    uint32_t count = 0;
    checkVk(vkEnumeratePhysicalDevices(instance, &count, nullptr), "Enumerate GPUs");
    std::vector<VkPhysicalDevice> devices(count);
    checkVk(vkEnumeratePhysicalDevices(instance, &count, devices.data()), "Enumerate GPUs");
    for (auto candidate : devices)
    {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(candidate, &properties);
        VkPhysicalDeviceVulkan13Features features13{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        VkPhysicalDeviceVulkan12Features features12{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        features13.pNext = &features12;
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        features.pNext = &features13;
        vkGetPhysicalDeviceFeatures2(candidate, &features);
        if (properties.apiVersion < VK_API_VERSION_1_3 ||
            properties.limits.maxPerStageDescriptorSamplers < samplers ||
            properties.limits.maxPerStageDescriptorSampledImages < samplers ||
            properties.limits.maxVertexOutputComponents < 76 ||
            properties.limits.maxFragmentInputComponents < 76 || !features13.dynamicRendering ||
            !features13.synchronization2 || !features13.shaderDemoteToHelperInvocation)
            continue;

        uint32_t extensionCount = 0;
        checkVk(vkEnumerateDeviceExtensionProperties(candidate, nullptr, &extensionCount, nullptr),
                "Enumerate device extensions");
        std::vector<VkExtensionProperties> extensions(extensionCount);
        checkVk(vkEnumerateDeviceExtensionProperties(candidate, nullptr, &extensionCount,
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
            checkVk(vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface, &supported),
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
        checkVk(vkGetPhysicalDeviceSurfaceFormatsKHR(candidate, surface, &formatCount, nullptr),
                "Query surface formats");
        checkVk(vkGetPhysicalDeviceSurfacePresentModesKHR(candidate, surface, &modeCount, nullptr),
                "Query present modes");
        if (graphics == UINT32_MAX || present == UINT32_MAX || !formatCount || !modeCount)
            continue;
        physicalDevice = candidate;
        memoryBudget_ = std::ranges::any_of(
            extensions,
            [](const auto& p)
            {
                return std::strcmp(p.extensionName, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME) == 0;
            });
        timestampBits = families[graphics].timestampValidBits;
        timestampPeriod = properties.limits.timestampPeriod;
        bcTextures = features.features.textureCompressionBC != VK_FALSE;
        // The shared vertex shader needs a fifth storage buffer for the per-draw data.
        const auto& limits = properties.limits;
        if (features.features.multiDrawIndirect && features.features.drawIndirectFirstInstance &&
            limits.maxPerStageDescriptorStorageBuffers >= 5 &&
            limits.maxDescriptorSetStorageBuffers >= 9)
        {
            maxIndirectDraws = limits.maxDrawIndirectCount;
            // Set 4 adds a fragment SSBO and a fully populated combined sampler array.
            constexpr auto totalSamplers = samplers + textureTableSize;
            bindless = features.features.shaderSampledImageArrayDynamicIndexing &&
                       limits.maxBoundDescriptorSets >= 5 &&
                       limits.maxPerStageDescriptorSamplers >= totalSamplers &&
                       limits.maxPerStageDescriptorSampledImages >= totalSamplers &&
                       limits.maxDescriptorSetSamplers >= totalSamplers &&
                       limits.maxDescriptorSetSampledImages >= totalSamplers &&
                       limits.maxDescriptorSetStorageBuffers >= 10 &&
                       limits.maxPerStageResources >= totalSamplers + 6;
            // The optional compaction pass adds one storage buffer to the frame set.
            if (features12.drawIndirectCount &&
                limits.maxDescriptorSetStorageBuffers >= 10u + bindless)
                maxCompactBatches = limits.maxComputeWorkGroupCount[0];
            maxCullingInputs = static_cast<uint32_t>(
                std::min<uint64_t>(limits.maxStorageBufferRange / sizeof(GpuDraw),
                                   uint64_t(limits.maxComputeWorkGroupCount[0]) * 64));
        }
        graphicsFamily = graphics;
        presentFamily = present;
        std::cout << "Vulkan GPU: " << properties.deviceName << std::endl;
        break;
    }
    if (!physicalDevice)
        throw std::runtime_error("No GPU supports Vulkan 1.3, graphics/compute, dynamic rendering, "
                                 "synchronization2, presentation and the PBR shader limits");

    const float priority = 1.0f;
    const std::array families{graphicsFamily, presentFamily};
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
    VkPhysicalDeviceVulkan12Features features12{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    features12.drawIndirectCount = maxCompactBatches != 0;
    features.pNext = &features12;
    VkPhysicalDeviceFeatures enabled{};
    enabled.textureCompressionBC = bcTextures;
    enabled.multiDrawIndirect = maxIndirectDraws != 0;
    enabled.drawIndirectFirstInstance = maxIndirectDraws != 0;
    enabled.shaderSampledImageArrayDynamicIndexing = bindless;
    const char* extensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME,
                                VK_EXT_MEMORY_BUDGET_EXTENSION_NAME};
    VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    info.pNext = &features;
    info.pEnabledFeatures = &enabled;
    info.queueCreateInfoCount = static_cast<uint32_t>(queues.size());
    info.pQueueCreateInfos = queues.data();
    info.enabledExtensionCount = memoryBudget_ ? 2 : 1;
    info.ppEnabledExtensionNames = extensions;
    checkVk(vkCreateDevice(physicalDevice, &info, nullptr, &device), "Create logical device");
    vkGetDeviceQueue(device, graphicsFamily, 0, &graphicsQueue);
    vkGetDeviceQueue(device, presentFamily, 0, &presentQueue);
}

VulkanContext::~VulkanContext()
{
    allocator.destroy();
    if (device)
        vkDestroyDevice(device, nullptr);
    if (surface)
        vkDestroySurfaceKHR(instance, surface, nullptr);
    if (messenger)
    {
        auto destroyMessenger = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
        destroyMessenger(instance, messenger, nullptr);
    }
    if (instance)
        vkDestroyInstance(instance, nullptr);
}
