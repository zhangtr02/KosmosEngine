#pragma once

#include "VulkanAllocator.h"
#include <cstdint>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <vulkan/vulkan.h>

struct GLFWwindow;

inline void checkVk(VkResult result, const char* operation)
{
    if (result != VK_SUCCESS)
        throw std::runtime_error(std::string(operation) + ": VkResult " + std::to_string(result));
}

struct VulkanContext;
struct UploadCommands
{
    explicit UploadCommands(const VulkanContext& context);
    UploadCommands(const UploadCommands&) = delete;
    UploadCommands& operator=(const UploadCommands&) = delete;
    VkDevice device;
    VkCommandPool pool{};
    VkCommandBuffer command{};
    VkFence fence{};
    ~UploadCommands();

  private:
    // Delegate first so the destructor also runs if Vulkan allocation fails.
    explicit UploadCommands(VkDevice gpu) : device(gpu) {}
};

struct VulkanContext
{
    VulkanContext() = default;
    VulkanContext(const VulkanContext&) = delete;
    VulkanContext& operator=(const VulkanContext&) = delete;
    ~VulkanContext();
    void initialize(GLFWwindow* window);
    VulkanAllocator allocator;
    VkInstance instance{};
    VkDebugUtilsMessengerEXT messenger{};
    VkSurfaceKHR surface{};
    VkPhysicalDevice physicalDevice{};
    bool supportsGpuDriven() const { return maxIndirectDraws != 0; }
    bool bcTextures{};
    bool bindless{};
    uint32_t maxCompactBatches{}; // Zero when GPU draw counts are unavailable.
    uint32_t maxIndirectDraws{};  // Zero keeps the direct path on unsupported devices.
    uint32_t maxCullingInputs{};
    VkDevice device{};
    uint32_t graphicsFamily{};
    uint32_t presentFamily{};
    VkQueue graphicsQueue{};
    VkQueue presentQueue{};
    std::mutex queueMutex;

    uint32_t timestampBits{};
    float timestampPeriod{};

    VkPipeline createComputePipeline(VkPipelineLayout layout, const char* filename);
    VulkanBuffer uploadBuffer(const void* data, VkDeviceSize size, VkBufferUsageFlags usage,
                              const UploadCommands& upload);
    void beginUpload(VkCommandBuffer command);
    void endUpload(VkCommandBuffer command, VkFence fence = VK_NULL_HANDLE);
    VulkanImage createImage(VkExtent2D extent, VkFormat format, VkImageUsageFlags usage,
                            VkImageAspectFlags aspect, uint32_t mipLevels = 1,
                            VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT,
                            uint32_t layers = 1, bool cube = false, uint32_t depth = 1);
    void destroyImage(VulkanImage& image);
    VulkanImage uploadImage(const void* pixels, VkExtent2D extent, VkFormat format,
                            VkDeviceSize bytes, uint32_t mipLevels, VkCommandBuffer command,
                            VkFence fence = VK_NULL_HANDLE, std::span<const size_t> mipOffsets = {},
                            uint32_t depth = 1);
    void generateMipmaps(const VulkanImage& image, VkExtent2D extent, uint32_t copiedLevels,
                         uint32_t mipLevels, VkCommandBuffer command);
    // The source level stays in TRANSFER_SRC. All higher levels become shader-readable.
    void blitMipmaps(const VulkanImage& image, VkExtent2D extent, uint32_t sourceLevel,
                     uint32_t mipLevels, VkCommandBuffer command);

  private:
    bool memoryBudget_{};

    void createInstance();
    void createDevice();
};
