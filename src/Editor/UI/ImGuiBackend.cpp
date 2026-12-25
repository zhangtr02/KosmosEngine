#include "ImGuiBackend.h"
#include "Platform/Window.h"
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>
#include <stdexcept>

ImGuiBackend::ImGuiBackend(Window& window, VulkanOverlay& target) : window_(window), target_(target)
{
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    try
    {
        ImGui::GetIO().IniFilename = nullptr;
        loadFonts();
        if (!ImGui_ImplGlfw_InitForVulkan(window_.nativeHandle(), true))
            throw std::runtime_error("Initialize ImGui GLFW backend");
        syncOverlay();
        target_.draw = [this](VkCommandBuffer command)
        {
            // A resize can replace the swapchain between NewFrame and overlay recording.
            if (target_.format != format_ || target_.imageCount != imageCount_)
                return;
            std::lock_guard lock(target_.queueMutex);
            ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), command);
        };
    }
    catch (...)
    {
        destroyOverlay();
        throw;
    }
}

ImGuiBackend::~ImGuiBackend() { destroyOverlay(); }

void ImGuiBackend::destroyOverlay()
{
    target_.draw = {};
    // The runtime may still be finishing a canceled upload on the same queue.
    std::lock_guard lock(target_.queueMutex);
    vkDeviceWaitIdle(target_.device);
    const auto& io = ImGui::GetIO();
    if (io.BackendRendererUserData)
        ImGui_ImplVulkan_Shutdown();
    if (io.BackendPlatformUserData)
        ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
}

void ImGuiBackend::syncOverlay()
{
    const auto& target = target_;
    if (format_ == target.format && imageCount_ == target.imageCount)
        return;
    std::lock_guard lock(target_.queueMutex);
    if (ImGui::GetIO().BackendRendererUserData)
    {
        if (vkDeviceWaitIdle(target.device) != VK_SUCCESS)
            throw std::runtime_error("Wait for editor overlay");
        ImGui_ImplVulkan_Shutdown();
    }
    format_ = target.format;
    imageCount_ = target.imageCount;
    ImGui_ImplVulkan_InitInfo info{};
    info.ApiVersion = VK_API_VERSION_1_3;
    info.Instance = target.instance;
    info.PhysicalDevice = target.physicalDevice;
    info.Device = target.device;
    info.QueueFamily = target.queueFamily;
    info.Queue = target.queue;
    info.DescriptorPoolSize = IMGUI_IMPL_VULKAN_MINIMUM_SAMPLED_IMAGE_POOL_SIZE;
    info.MinImageCount = 2;
    info.ImageCount = target.imageCount;
    info.UseDynamicRendering = true;
    auto& dynamic = info.PipelineInfoMain.PipelineRenderingCreateInfo;
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    dynamic.colorAttachmentCount = 1;
    dynamic.pColorAttachmentFormats = &format_;
    if (!ImGui_ImplVulkan_Init(&info))
        throw std::runtime_error("Initialize ImGui Vulkan backend");
}

float ImGuiBackend::beginFrame(bool mouseCaptured)
{
    syncOverlay();
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    const float uiScale = updateStyle();
    auto& io = ImGui::GetIO();
    if (mouseCaptured)
        io.ConfigFlags |= ImGuiConfigFlags_NoMouse;
    else
        io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;

    ImGui::NewFrame();
    return uiScale;
}
