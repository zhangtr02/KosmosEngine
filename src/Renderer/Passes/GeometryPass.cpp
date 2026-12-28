#include "GeometryPass.h"
#include "Renderer/Frame/FrameContext.h"
#include "Renderer/RendererSettings.h"
#include "Renderer/Resources/GpuModel.h"
#include "Renderer/ShaderTypes.h"
#include <algorithm>

void GeometryPass::record(std::span<const DrawItem> draws, PipelineType type, int shadowView,
                          VkPipeline opaqueDepth) const
{
    if (draws.empty())
        return;
    auto& frame = frames_.current();
    const bool transparent = type == PipelineType::Transparent;
    const auto& pipelines = pipelines_.geometry(type);
    const auto* bindlessPipelines = type == PipelineType::Mesh ? &pipelines_.bindlessPipelines
                                    : type == PipelineType::Surface
                                        ? &pipelines_.bindlessSurfacePipelines
                                        : nullptr;
    vkCmdBindDescriptorSets(frame.command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            pipelines_.geometryLayout, 1, 1, &frame.resources.set, 0, nullptr);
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
                vkCmdBindDescriptorSets(frame.command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        pipelines_.geometryLayout, 4, 1, &boundTable, 0, nullptr);
            }
        }
        else if (type == PipelineType::Mesh && materialIndex == 0)
            pipeline = material.alphaMode == AlphaMode::Mask
                           ? pipelines_.maskedPipelines[topology]
                           : pipelines_.standardPipelines[topology];
        if (pipeline != boundPipeline)
        {
            vkCmdBindPipeline(frame.command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            boundPipeline = pipeline;
        }
        // Cube projections omit the screen Y flip. A mirrored node also reverses winding.
        const bool clockwise = (shadowView >= 0) != renderable.mirrored;
        if (model.geometry.get() != boundGeometry)
        {
            const VkDeviceSize offset = 0;
            vkCmdBindVertexBuffers(frame.command, 0, 1, &model.geometry->vertices.handle, &offset);
            vkCmdBindIndexBuffer(frame.command, model.geometry->indices.handle, 0,
                                 VK_INDEX_TYPE_UINT32);
            boundGeometry = model.geometry.get();
        }
        const VkCullModeFlags cull =
            renderable.doubleSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
        if (cull != boundCull)
        {
            vkCmdSetCullMode(frame.command, cull);
            boundCull = cull;
        }
        const auto descriptor = model.materials.descriptor(primitive.materialIndex);
        if (descriptor != boundDescriptor)
        {
            vkCmdBindDescriptorSets(frame.command, VK_PIPELINE_BIND_POINT_GRAPHICS,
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
                      settings_.ambientOcclusion ? values.occlusionStrength : 0.0f),
            values.emissiveFactor * values.emissiveStrength *
                (settings_.emissive ? settings_.emissiveStrength : 0.0f),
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
            constants.materialParams.w = settings_.ambientOcclusion ? 1.0f : 0.0f;
            constants.emissiveFactor =
                glm::vec3(settings_.emissive ? settings_.emissiveStrength : 0.0f);
        }
        vkCmdPushConstants(frame.command, pipelines_.geometryLayout,
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(constants), &constants);
        const auto winding = clockwise ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
        if (winding != boundWinding)
        {
            vkCmdSetFrontFace(frame.command, winding);
            boundWinding = winding;
        }
        if (indirect)
        {
            constexpr auto stride = sizeof(VkDrawIndexedIndirectCommand);
            const auto compact =
                type == PipelineType::Mesh ? item.forwardCompact : item.depthCompact;
            if (compact)
            {
                const auto buffer = frame.resources.commands();
                vkCmdDrawIndexedIndirectCount(frame.command, buffer, (compact + 1) * stride, buffer,
                                              compact * stride, count, stride);
                ++frame.profiler.current.meshDraws;
            }
            else
            {
                for (uint32_t offset = 0; offset < count;)
                {
                    const auto size = std::min(count - offset, context_.maxIndirectDraws);
                    vkCmdDrawIndexedIndirect(frame.command, frame.resources.commands(),
                                             (item.firstCommand + offset) * stride, size, stride);
                    ++frame.profiler.current.meshDraws;
                    offset += size;
                }
            }
            draws = draws.subspan(count);
        }
        else
        {
            ++frame.profiler.current.meshDraws;
            vkCmdDrawIndexed(frame.command, primitive.indexCount, primitive.instanceCount,
                             primitive.firstIndex, primitive.vertexOffset, primitive.firstInstance);
            if (primitive.topology == PrimitiveTopology::Triangles)
                frame.profiler.current.triangles +=
                    uint64_t(primitive.indexCount / 3) * primitive.instanceCount;
            draws = draws.subspan(1);
        }
    }
}
