#pragma once

#include "Renderer/PostProcess/Exposure.h"
#include "Renderer/Scene/RenderScene.h"
#include "Renderer/Vulkan/VulkanContext.h"

struct RendererSettings;
struct GpuScene;

// Only animated instances own a copy of node and deformation data.
struct PreviousInstance
{
    glm::mat4 transform;
    uint64_t revision{};
    std::vector<glm::mat4> nodes;
    std::vector<glm::mat4> joints;
    std::vector<float> weights;
    std::vector<uint8_t> visibility;
};

// Temporal data for one view. A camera cut invalidates samples without reallocating images.
class FrameHistory
{
  public:
    explicit FrameHistory(VulkanContext& context) : context_(context) {}
    FrameHistory(const FrameHistory&) = delete;
    FrameHistory& operator=(const FrameHistory&) = delete;

    void reset();
    void prepare(GpuScene& scene, std::span<const ModelInstance> instances, bool reflections,
                 VkExtent2D extent, const RendererSettings& settings);
    void releaseReflections();
    void releaseTemporalAA();
    void commit(const GpuScene& scene, std::span<const ModelInstance> instances);
    std::span<const PreviousInstance> previousInstances() const { return taa_.instances; }
    Exposure exposure;
    const VulkanImage& currentTaa() const { return taa_.current; }
    const VulkanImage& previousTaa() const { return taa_.previous; }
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
    };
    ReflectionHistory reflections_;

    struct TemporalAAHistory
    {
        VulkanImage current, previous;
        uint32_t sampleIndex{};
        bool valid{};
        bool velocityView{};
        std::vector<PreviousInstance> instances;
    };
    TemporalAAHistory taa_;

    struct CameraHistory
    {
        glm::mat4 viewProjection{1.0f};
        glm::vec2 jitter{};
        glm::vec3 position{}, forward{};
        struct Identity
        {
            ModelId model;
            uint32_t object;
            uint32_t variant;
            bool operator==(const Identity&) const = default;
        };
        std::vector<Identity> models;
    };
    CameraHistory camera_;
    void allocateReflections(VkExtent2D extent);
};
