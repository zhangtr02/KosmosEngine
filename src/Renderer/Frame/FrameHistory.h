#pragma once

#include "Renderer/PostProcess/Exposure.h"
#include "Renderer/Scene/RenderScene.h"
#include "Renderer/Vulkan/VulkanContext.h"

struct RendererSettings;
struct GpuScene;

// Temporal data for one view. A camera cut invalidates samples without reallocating images.
class FrameHistory
{
  public:
    explicit FrameHistory(VulkanContext& context) : context_(context) {}
    FrameHistory(const FrameHistory&) = delete;
    FrameHistory& operator=(const FrameHistory&) = delete;

    void reset();
    void prepareReflections(GpuScene& scene, std::span<const ModelInstance> instances, bool enabled,
                            VkExtent2D extent, const RendererSettings& settings);
    void releaseReflections();
    void commit(const GpuScene& scene, std::span<const ModelInstance> instances);
    Exposure exposure;
    VulkanImage currentColor() const;
    const VulkanImage& previousColor() const { return reflections_.previous.image; }
    uint32_t mipLevels() const { return reflections_.mipLevels; }

  private:
    VulkanContext& context_;
    struct HistoryImage
    {
        VulkanImage image;
        VkImageView attachment{}; // Only mip 0 is rendered, resolved and postprocessed.
    };
    struct ReflectionHistory
    {
        HistoryImage current, previous;
        uint32_t mipLevels{};
        glm::mat4 viewProjection{1.0f};
        glm::vec3 position{}, forward{};
        std::vector<ModelId> models;
    };
    ReflectionHistory reflections_;
};
