#include "VulkanPipelines.h"
#include "Assets/AssetPath.h"
#include "Core/SystemPaths.h"
#include "Renderer/ShaderTypes.h"
#include <algorithm>
#include <filesystem>
#include <fstream>

static VkShaderModule loadShader(VkDevice device, const char* filename)
{
    const auto path = executableDirectory() / "shaders" / filename;
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file)
        throw std::runtime_error("Cannot open shader: " + pathUtf8(path));
    const auto size = file.tellg();
    if (size <= 0 || size % sizeof(uint32_t) != 0)
        throw std::runtime_error("Invalid SPIR-V size: " + pathUtf8(path));
    std::vector<uint32_t> code(static_cast<size_t>(size) / sizeof(uint32_t));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(code.data()), static_cast<std::streamsize>(size)))
        throw std::runtime_error("Cannot read shader: " + pathUtf8(path));
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = static_cast<size_t>(size);
    info.pCode = code.data();
    VkShaderModule shader{};
    checkVk(vkCreateShaderModule(device, &info, nullptr, &shader), "Create shader module");
    return shader;
}

VkPipeline VulkanContext::createComputePipeline(VkPipelineLayout layout, const char* filename)
{
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.module = loadShader(device, filename);
    info.stage.pName = "computeMain";
    info.layout = layout;
    VkPipeline pipeline{};
    const auto result =
        vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
    vkDestroyShaderModule(device, info.stage.module, nullptr);
    checkVk(result, "Create compute pipeline");
    return pipeline;
}

VulkanPipelines::TopologyPipelines& VulkanPipelines::geometry(PipelineType type)
{
    switch (type)
    {
    case PipelineType::Mesh:
        return meshPipelines;
    case PipelineType::Standard:
        return standardPipelines;
    case PipelineType::Bindless:
        return bindlessPipelines;
    case PipelineType::StandardMasked:
        return maskedPipelines;
    case PipelineType::Transparent:
        return transparentPipelines;
    case PipelineType::DebugMesh:
        return debugMeshPipelines;
    case PipelineType::DebugTransparent:
        return debugTransparentPipelines;
    case PipelineType::DebugBindless:
        return debugBindlessPipelines;
    case PipelineType::Velocity:
        return velocityPipelines;
    case PipelineType::Picking:
        return pickingPipelines;
    case PipelineType::Depth:
        return depthPipelines;
    case PipelineType::Surface:
        return surfacePipelines;
    case PipelineType::BindlessSurface:
        return bindlessSurfacePipelines;
    default:
        throw std::logic_error("Expected a geometry pipeline");
    }
}

void VulkanPipelines::create(PipelineType type, VkFormat presentationFormat, VkFormat depthFormat,
                             VkSampleCountFlagBits sampleCount)
{
    const bool surface = type == PipelineType::Surface || type == PipelineType::BindlessSurface;
    const bool bindless = type == PipelineType::Bindless || type == PipelineType::BindlessSurface ||
                          type == PipelineType::DebugBindless;
    const bool debug = type == PipelineType::DebugMesh || type == PipelineType::DebugTransparent ||
                       type == PipelineType::DebugBindless;
    const bool standard =
        bindless || type == PipelineType::Standard || type == PipelineType::StandardMasked;
    const bool transparent =
        type == PipelineType::Transparent || type == PipelineType::DebugTransparent;
    const bool mesh = !surface && (type == PipelineType::Mesh || standard || transparent || debug);
    const bool picking = type == PipelineType::Picking;
    const bool depthOnly = type == PipelineType::Depth;
    const bool velocity = type == PipelineType::Velocity;
    const bool depthVertex = picking || depthOnly || velocity;
    const bool geometry = mesh || depthVertex || surface;
    const bool ssao = type == PipelineType::Ssao;
    const bool bloom = type == PipelineType::Bloom;
    const bool hiZ = type == PipelineType::HiZ;
    const bool ssr = type == PipelineType::Ssr;
    const bool taa = type == PipelineType::Taa;
    const bool temporal = ssr || taa;
    const bool filter = bloom || ssao || hiZ;
    const bool postprocess = type == PipelineType::Postprocess;
    auto& pipelineLayout = filter        ? filterPipelineLayout
                           : temporal    ? temporalPipelineLayout
                           : postprocess ? postprocessPipelineLayout
                                         : geometryLayout;
    if (!pipelineLayout)
    {
        const VkPushConstantRange push{
            VkShaderStageFlags(filter ? VK_SHADER_STAGE_FRAGMENT_BIT
                                      : VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT),
            0, filter ? uint32_t(sizeof(glm::vec4)) : uint32_t(sizeof(DrawConstants))};
        VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        const std::array sceneLayouts{descriptorLayout, frameLayout, filterDescriptorLayout,
                                      screenLayout, materialTableLayout};
        layout.setLayoutCount = geometry ? (context_.bindless ? 5u : 4u) : 1u;
        layout.pSetLayouts = filter        ? &filterDescriptorLayout
                             : temporal    ? &temporalDescriptorLayout
                             : postprocess ? &postprocessDescriptorLayout
                                           : sceneLayouts.data();
        layout.pushConstantRangeCount = geometry || filter ? 1 : 0;
        layout.pPushConstantRanges = &push;
        checkVk(vkCreatePipelineLayout(context_.device, &layout, nullptr, &pipelineLayout),
                "Create pipeline layout");
    }

    std::array<VkShaderModule, 2> modules{};
    try
    {
        const std::string shader = velocity          ? "velocity"
                                   : bindless        ? "bindless"
                                   : standard        ? "standard"
                                   : depthOnly       ? "depth"
                                   : picking         ? "picking"
                                   : mesh || surface ? "forward"
                                   : ssao            ? "ssao"
                                   : hiZ             ? "hiz"
                                   : taa             ? "taa"
                                   : ssr             ? "ssr"
                                   : bloom           ? "bloom"
                                                     : "postprocess";
        const bool directOnly = geometry && !velocity && !context_.maxIndirectDraws;
        const auto vertexShader = directOnly ? "direct_" + shader : shader;
        modules[0] = loadShader(context_.device, (vertexShader + ".vertex.spv").c_str());
        const std::string fragment = debug && bindless                      ? "bindless_debug"
                                     : debug                                ? "debug"
                                     : type == PipelineType::StandardMasked ? "standard_masked"
                                     : surface && bindless                  ? "bindless_surface"
                                     : surface                              ? "surface"
                                                                            : shader;
        modules[1] = loadShader(context_.device, (fragment + ".fragment.spv").c_str());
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
            depthVertex ? static_cast<uint32_t>(shadowAttributes.size())
            : standard  ? static_cast<uint32_t>(attributes.size() - 1)
            : geometry  ? static_cast<uint32_t>(attributes.size())
                        : 0;
        vertex.pVertexAttributeDescriptions =
            depthVertex ? shadowAttributes.data() : attributes.data();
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
        samples.rasterizationSamples = mesh ? sampleCount : VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo depth{
            VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        depth.depthTestEnable = geometry;
        depth.depthWriteEnable = geometry && !transparent && !velocity;
        // Camera passes use reversed Z. The shared depth pipeline also renders forward-Z shadows.
        depth.depthCompareOp = velocity ? VK_COMPARE_OP_EQUAL : VK_COMPARE_OP_GREATER;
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
        rendering.pColorAttachmentFormats = postprocess ? &presentationFormat
                                            : picking   ? &objectIdFormat
                                            : ssao      ? &aoFormat
                                            : hiZ       ? &hiZFormat
                                                        : &hdrFormat;
        rendering.depthAttachmentFormat = geometry ? depthFormat : VK_FORMAT_UNDEFINED;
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
            auto& pipelines = this->geometry(type);
            constexpr std::array topologies{VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
                                            VK_PRIMITIVE_TOPOLOGY_LINE_LIST,
                                            VK_PRIMITIVE_TOPOLOGY_POINT_LIST};
            static_assert(topologies.size() == TopologyPipelines{}.size());
            for (size_t i = 0; i < (bindless ? 1u : pipelines.size()); ++i)
            {
                assembly.topology = topologies[i];
                checkVk(vkCreateGraphicsPipelines(context_.device, VK_NULL_HANDLE, 1, &info,
                                                  nullptr, &pipelines[i]),
                        "Create geometry pipeline");
            }
            if (depthOnly)
            {
                // Opaque sun casters only need rasterized depth. Masks still need alpha testing,
                // and local lights write radial depth in the fragment shader.
                assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
                info.stageCount = 1;
                checkVk(vkCreateGraphicsPipelines(context_.device, VK_NULL_HANDLE, 1, &info,
                                                  nullptr, &opaqueSunDepth),
                        "Create opaque sun depth pipeline");
            }
        }
        else
        {
            auto& pipeline = ssao    ? ssaoPipeline
                             : hiZ   ? hiZPipeline
                             : taa   ? taaPipeline
                             : ssr   ? ssrPipeline
                             : bloom ? bloomPipeline
                                     : postprocessPipeline;
            checkVk(vkCreateGraphicsPipelines(context_.device, VK_NULL_HANDLE, 1, &info, nullptr,
                                              &pipeline),
                    "Create graphics pipeline");
        }
    }
    catch (...)
    {
        for (auto module : modules)
            vkDestroyShaderModule(context_.device, module, nullptr);
        throw;
    }
    // Pipeline creation consumes the shader code; modules need not stay alive.
    for (auto module : modules)
        vkDestroyShaderModule(context_.device, module, nullptr);
}

void VulkanPipelines::reset(TopologyPipelines& pipelines)
{
    for (auto& pipeline : pipelines)
    {
        vkDestroyPipeline(context_.device, pipeline, nullptr);
        pipeline = VK_NULL_HANDLE;
    }
}

void VulkanPipelines::resetForward()
{
    reset(meshPipelines);
    reset(standardPipelines);
    reset(bindlessPipelines);
    reset(maskedPipelines);
    reset(transparentPipelines);
    reset(debugMeshPipelines);
    reset(debugTransparentPipelines);
    reset(debugBindlessPipelines);
}

void VulkanPipelines::destroy()
{
    resetForward();
    reset(depthPipelines);
    reset(surfacePipelines);
    reset(bindlessSurfacePipelines);
    vkDestroyPipeline(context_.device, opaqueSunDepth, nullptr);
    reset(pickingPipelines);
    reset(velocityPipelines);
    vkDestroyPipeline(context_.device, bloomPipeline, nullptr);
    vkDestroyPipeline(context_.device, ssaoPipeline, nullptr);
    vkDestroyPipeline(context_.device, hiZPipeline, nullptr);
    vkDestroyPipeline(context_.device, ssrPipeline, nullptr);
    vkDestroyPipeline(context_.device, taaPipeline, nullptr);
    vkDestroyPipeline(context_.device, postprocessPipeline, nullptr);
    vkDestroyPipelineLayout(context_.device, geometryLayout, nullptr);
    vkDestroyPipelineLayout(context_.device, filterPipelineLayout, nullptr);
    vkDestroyPipelineLayout(context_.device, temporalPipelineLayout, nullptr);
    vkDestroyPipelineLayout(context_.device, postprocessPipelineLayout, nullptr);
    vkDestroyDescriptorSetLayout(context_.device, descriptorLayout, nullptr);
    vkDestroyDescriptorSetLayout(context_.device, materialTableLayout, nullptr);
    vkDestroyDescriptorSetLayout(context_.device, frameLayout, nullptr);
    vkDestroyDescriptorSetLayout(context_.device, screenLayout, nullptr);
    vkDestroyDescriptorSetLayout(context_.device, temporalDescriptorLayout, nullptr);
    vkDestroyDescriptorSetLayout(context_.device, filterDescriptorLayout, nullptr);
    vkDestroyDescriptorSetLayout(context_.device, postprocessDescriptorLayout, nullptr);
}
