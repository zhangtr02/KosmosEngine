#pragma once

#include "Assets/Model/ImportedModel.h"
#include "VulkanContext.h"
#include <array>

inline constexpr VkFormat objectIdFormat = VK_FORMAT_R32_UINT;
inline constexpr VkFormat hiZFormat = VK_FORMAT_R32_SFLOAT;
inline constexpr VkFormat hdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
inline constexpr VkFormat aoFormat = VK_FORMAT_R16G16_SFLOAT; // Visibility and linear view depth.

enum class PipelineType
{
    Mesh,
    Standard,
    Bindless,
    StandardMasked,
    Transparent,
    Picking,
    Depth,
    Surface,
    BindlessSurface,
    Ssao,
    HiZ,
    Ssr,
    Bloom,
    Postprocess
};
// Both SSAO and Bloom run an initial pass followed by two separable blur passes.
struct ScreenFilter
{
    VkPipeline pipeline{};
    std::array<VkDescriptorSet, 3> sets{};
};

class VulkanPipelines
{
  public:
    explicit VulkanPipelines(VulkanContext& context) : context_(context) {}
    using TopologyPipelines = std::array<VkPipeline, static_cast<size_t>(PrimitiveTopology::Count)>;

    void create(PipelineType type, VkFormat presentationFormat, VkFormat depthFormat,
                VkSampleCountFlagBits sampleCount);
    TopologyPipelines& geometry(PipelineType type);
    void reset(TopologyPipelines& pipelines);
    void destroy();

    ScreenFilter ssaoFilter;
    ScreenFilter bloomFilter;
    VkPipeline hiZPipeline{};
    VkDescriptorSetLayout ssrDescriptorLayout{};
    VkPipelineLayout ssrPipelineLayout{};
    VkPipeline ssrPipeline{};
    VkDescriptorSetLayout screenLayout{};
    VkDescriptorSetLayout descriptorLayout{};
    VkDescriptorSetLayout materialTableLayout{};
    VkDescriptorSetLayout frameLayout{};
    VkPipelineLayout geometryLayout{};
    TopologyPipelines meshPipelines{}; // Full material extensions and transmission.
    TopologyPipelines standardPipelines{};
    TopologyPipelines bindlessPipelines{};
    TopologyPipelines maskedPipelines{};
    TopologyPipelines transparentPipelines{};
    TopologyPipelines pickingPipelines{};
    TopologyPipelines depthPipelines{};
    TopologyPipelines surfacePipelines{};
    TopologyPipelines bindlessSurfacePipelines{};
    VkPipeline opaqueSunDepth{};
    VkDescriptorSetLayout filterDescriptorLayout{};
    VkPipelineLayout filterPipelineLayout{};
    VkDescriptorSetLayout postprocessDescriptorLayout{};
    VkPipelineLayout postprocessPipelineLayout{};
    VkPipeline postprocessPipeline{};

  private:
    VulkanContext& context_;
};
