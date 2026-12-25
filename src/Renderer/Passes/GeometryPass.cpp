#include "Renderer/Renderer.h"
#include "Renderer/ShaderTypes.h"
#include <algorithm>

void Renderer::recordGeometry(std::span<const DrawItem> draws, PipelineType type, int shadowView,
                              VkPipeline opaqueDepth)
{
    if (draws.empty())
        return;
    const bool transparent = type == PipelineType::Transparent;
    const auto& pipelines = pipelines_.geometry(type);
    const auto* bindlessPipelines = type == PipelineType::Mesh ? &pipelines_.bindlessPipelines
                                    : type == PipelineType::Surface
                                        ? &pipelines_.bindlessSurfacePipelines
                                        : nullptr;
    vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            pipelines_.geometryLayout, 1, 1, &frame_.set, 0, nullptr);
    VkPipeline boundPipeline = VK_NULL_HANDLE;
    const GpuGeometry* boundGeometry = nullptr;
    VkDescriptorSet boundDescriptor{}, boundTable{};
    VkCullModeFlags boundCull = VK_CULL_MODE_FLAG_BITS_MAX_ENUM;
    VkFrontFace boundWinding = VK_FRONT_FACE_MAX_ENUM;
    while (!draws.empty())
    {
        const auto& item = draws.front();
        const auto& renderable = *item.renderable;
        // Only the camera queue has indirect batches. Shadow queues stay direct.
        const auto count = type == PipelineType::Mesh ? item.forwardCount : item.depthCount;
        const bool indirect = count != 0;
        const bool bindless = bindlessPipelines && indirect && renderable.supportsBindless();
        const auto& instance = *renderable.instance;
        const auto& primitive = *renderable.primitive;
        const auto& source = *instance.source;
        const auto& model = *instance.gpu;
        const auto& material = model.materials.definitions[primitive.materialIndex];
        const auto& values = instance.materials[primitive.materialIndex];
        const auto materialIndex = values.gpuIndex ? instance.materialOffset + values.gpuIndex : 0;
        const bool skinned = primitive.skin != noSkin;
        const bool depthOnly = opaqueDepth && material.alphaMode == AlphaMode::Opaque &&
                               primitive.topology == PrimitiveTopology::Triangles;
        const auto topology = static_cast<size_t>(primitive.topology);
        auto pipeline = depthOnly ? opaqueDepth : pipelines[topology];
        // Index zero uses default material extensions. Animated UVs also need the full path.
        if (bindless)
        {
            pipeline = (*bindlessPipelines)[topology];
            if (model.materials.table != boundTable)
            {
                boundTable = model.materials.table;
                vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        pipelines_.geometryLayout, 4, 1, &boundTable, 0, nullptr);
            }
        }
        else if (type == PipelineType::Mesh && materialIndex == 0)
            pipeline = material.alphaMode == AlphaMode::Mask
                           ? pipelines_.maskedPipelines[topology]
                           : pipelines_.standardPipelines[topology];
        if (pipeline != boundPipeline)
        {
            vkCmdBindPipeline(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            boundPipeline = pipeline;
        }
        // Cube projections omit the screen Y flip. A mirrored node also reverses winding.
        const bool clockwise = (shadowView >= 0) != renderable.mirrored;
        if (model.geometry.get() != boundGeometry)
        {
            const VkDeviceSize offset = 0;
            vkCmdBindVertexBuffers(commandBuffer_, 0, 1, &model.geometry->vertices.handle, &offset);
            vkCmdBindIndexBuffer(commandBuffer_, model.geometry->indices.handle, 0,
                                 VK_INDEX_TYPE_UINT32);
            boundGeometry = model.geometry.get();
        }
        const VkCullModeFlags cull =
            renderable.doubleSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
        if (cull != boundCull)
        {
            vkCmdSetCullMode(commandBuffer_, cull);
            boundCull = cull;
        }
        const auto descriptor = model.materials.descriptor(primitive.materialIndex);
        if (descriptor != boundDescriptor)
        {
            vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    pipelines_.geometryLayout, 0, 1, &descriptor, 0, nullptr);
            boundDescriptor = descriptor;
        }
        float alphaCutoff = material.alphaMode == AlphaMode::Mask ? values.alphaCutoff : -1.0f;
        // A blended pixel has no unique owner. Pick the nearest non-negligible layer.
        if (type == PipelineType::Picking && material.alphaMode == AlphaMode::Blend)
            alphaCutoff = 0.01f;
        DrawConstants constants{
            renderable.transform,
            values.baseColorFactor,
            glm::vec4(values.normalScale, values.metallicFactor, values.roughnessFactor,
                      settings.ambientOcclusion ? values.occlusionStrength : 0.0f),
            values.emissiveFactor * values.emissiveStrength *
                (settings.emissive ? settings.emissiveStrength : 0.0f),
            skinned ? instance.jointOffset + primitive.skin : 0,
            alphaCutoff,
            type == PipelineType::Picking ? static_cast<int32_t>(instance.objectId) : shadowView,
            (indirect ? indirectFlag : 0) | (transparent ? blendFlag : 0) |
                (material.unlit ? unlitFlag : 0) |
                (primitive.flatMorphNormals ? flatMorphNormalsFlag : 0) |
                (primitive.deriveTangent ? deriveTangentFlag : 0) |
                (primitive.topology != PrimitiveTopology::Triangles ? nonTriangleFlag : 0) |
                (!primitive.hasNormals ? noNormalsFlag : 0) |
                (values.animatedUv ? animatedUvFlag : 0) |
                (model.environment.view ? authoredIblFlag : 0) |
                (model.materials.textures[material.textures[NormalSlot].image]->format ==
                         VK_FORMAT_BC5_UNORM_BLOCK
                     ? bc5NormalFlag
                     : 0) |
                (model.materials.textures[material.textures[ClearcoatNormalSlot].image]->format ==
                         VK_FORMAT_BC5_UNORM_BLOCK
                     ? bc5CoatNormalFlag
                     : 0) |
                (materialIndex << materialIndexShift),
            primitive.morphCount
                ? instance.morphOffset + source.model.scene->nodes[primitive.node].morphOffset
                : 0};
        if (bindless)
        {
            // Only the editor multipliers are shared by the whole material batch.
            constants.materialParams.w = settings.ambientOcclusion ? 1.0f : 0.0f;
            constants.emissiveFactor =
                glm::vec3(settings.emissive ? settings.emissiveStrength : 0.0f);
        }
        vkCmdPushConstants(commandBuffer_, pipelines_.geometryLayout,
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(constants), &constants);
        const auto winding = clockwise ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
        if (winding != boundWinding)
        {
            vkCmdSetFrontFace(commandBuffer_, winding);
            boundWinding = winding;
        }
        if (indirect)
        {
            constexpr auto stride = sizeof(VkDrawIndexedIndirectCommand);
            const auto compact =
                type == PipelineType::Mesh ? item.forwardCompact : item.depthCompact;
            if (compact)
            {
                const auto buffer = frame_.commands();
                vkCmdDrawIndexedIndirectCount(commandBuffer_, buffer, (compact + 1) * stride,
                                              buffer, compact * stride, count, stride);
                ++profiler_.current.meshDraws;
            }
            else
            {
                for (uint32_t offset = 0; offset < count;)
                {
                    const auto size = std::min(count - offset, context_.maxIndirectDraws);
                    vkCmdDrawIndexedIndirect(commandBuffer_, frame_.commands(),
                                             (item.firstCommand + offset) * stride, size, stride);
                    ++profiler_.current.meshDraws;
                    offset += size;
                }
            }
            draws = draws.subspan(count);
        }
        else
        {
            ++profiler_.current.meshDraws;
            vkCmdDrawIndexed(commandBuffer_, primitive.indexCount, primitive.instanceCount,
                             primitive.firstIndex, primitive.vertexOffset, primitive.firstInstance);
            if (primitive.topology == PrimitiveTopology::Triangles)
                profiler_.current.triangles +=
                    uint64_t(primitive.indexCount / 3) * primitive.instanceCount;
            draws = draws.subspan(1);
        }
    }
}

void Renderer::recordDepth(std::span<const DrawItem> draws, DepthPass type, uint32_t layer,
                           VkImageView cameraDepth, VkImageView surface)
{
    const bool camera = type == DepthPass::Camera;
    const bool sun = type == DepthPass::Directional;
    const bool point = type == DepthPass::Point, spot = type == DepthPass::Spot;
    const auto extent = camera ? halfExtent_ : (point || spot) ? pointShadowExtent : shadowExtent;
    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    depth.clearValue.depthStencil = {camera ? 0.0f : 1.0f, 0};
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea.extent = extent;
    rendering.layerCount = 1;
    rendering.pDepthAttachment = &depth;
    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    if (surface)
    {
        color.imageView = surface;
        color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachments = &color;
    }
    const VkViewport viewport{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, extent};
    vkCmdSetViewport(commandBuffer_, 0, 1, &viewport);
    vkCmdSetScissor(commandBuffer_, 0, 1, &scissor);
    vkCmdSetDepthCompareOp(commandBuffer_, camera ? VK_COMPARE_OP_GREATER : VK_COMPARE_OP_LESS);
    depth.imageView = camera  ? cameraDepth
                      : spot  ? spotShadowMap_.view
                      : point ? pointShadowFaces_[layer]
                              : shadowLayers_[layer];
    const int depthView = camera  ? cameraDepthView
                          : spot  ? spotShadowView
                          : point ? int(layer)
                                  : -1 - int(layer);
    vkCmdBeginRendering(commandBuffer_, &rendering);
    recordGeometry(draws, surface ? PipelineType::Surface : PipelineType::Depth, depthView,
                   sun ? pipelines_.opaqueSunDepth : VK_NULL_HANDLE);
    vkCmdEndRendering(commandBuffer_);
}
