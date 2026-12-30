#include "GeometryPass.h"
#include "Renderer/Frame/FrameContext.h"
#include "Renderer/RendererSettings.h"
#include "Renderer/Resources/GpuModel.h"
#include "Renderer/ShaderTypes.h"
#include <algorithm>

namespace
{
DrawConstants drawConstants(const Renderable& item, PipelineType type, int shadowView,
                            bool indirect, bool bindless, const RendererSettings& settings)
{
    const auto& primitive = *item.primitive;
    const auto& instance = *item.instance;
    const bool picking = type == PipelineType::Picking;
    DrawConstants draw{};
    draw.model = item.transform;
    draw.jointOffset = primitive.skin != noSkin ? instance.jointOffset + primitive.skin : 0;
    draw.alphaCutoff = -1.0f;
    draw.shadowViewOrObjectId = picking ? static_cast<int32_t>(instance.objectId) : shadowView;
    draw.flags = indirect ? indirectFlag : 0;
    if (primitive.morphCount)
        draw.morphWeightOffset =
            instance.morphOffset + instance.source->model.scene->nodes[primitive.node].morphOffset;

    // Opaque depth and picking only consume geometry. Keep alpha testing for masks and glass.
    if ((type == PipelineType::Depth || picking || type == PipelineType::Velocity) &&
        item.alphaMode == AlphaMode::Opaque)
        return draw;

    const auto& model = *instance.gpu;
    const auto& values = instance.materials[primitive.materialIndex];
    const auto materialIndex = values.gpuIndex ? instance.materialOffset + values.gpuIndex : 0;
    if (item.alphaMode == AlphaMode::Mask)
        draw.alphaCutoff = values.alphaCutoff;
    else if (picking && item.blended())
        draw.alphaCutoff = 0.01f; // Pick the nearest non-negligible layer.

    draw.baseColorFactor = values.baseColorFactor;
    draw.materialParams = {values.normalScale, values.metallicFactor, values.roughnessFactor,
                           settings.ambientOcclusion ? values.occlusionStrength : 0.0f};
    const float emissive = settings.emissive ? settings.emissiveStrength : 0.0f;
    draw.emissiveFactor = values.emissiveFactor * values.emissiveStrength * emissive;
    if (bindless)
    {
        // Only the editor multipliers are shared by the whole material batch.
        draw.materialParams.w = settings.ambientOcclusion ? 1.0f : 0.0f;
        draw.emissiveFactor = glm::vec3(emissive);
    }
    draw.flags |=
        (item.blended() && !picking ? blendFlag : 0) |
        model.materials.flags(primitive.materialIndex) |
        (primitive.flatMorphNormals ? flatMorphNormalsFlag : 0) |
        (primitive.deriveTangent ? deriveTangentFlag : 0) |
        (primitive.topology != PrimitiveTopology::Triangles ? nonTriangleFlag : 0) |
        (!primitive.hasNormals ? noNormalsFlag : 0) | (values.animatedUv ? animatedUvFlag : 0) |
        (model.environment.view ? authoredIblFlag : 0) | (materialIndex << materialIndexShift);
    return draw;
}
} // namespace

void GeometryPass::record(std::span<const DrawItem> draws, PipelineType type, int shadowView,
                          VkPipeline opaqueDepth) const
{
    if (draws.empty())
        return;
    auto& frame = frames_.current();
    const bool forward = type == PipelineType::Mesh || type == PipelineType::DebugMesh;
    const auto& pipelines = pipelines_.geometry(type);
    const auto* bindlessPipelines =
        type == PipelineType::Mesh        ? &pipelines_.bindlessPipelines
        : type == PipelineType::DebugMesh ? &pipelines_.debugBindlessPipelines
        : type == PipelineType::Surface   ? &pipelines_.bindlessSurfacePipelines
                                          : nullptr;
    vkCmdBindDescriptorSets(frame.command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            pipelines_.geometryLayout, 1, 1, &frame.resources.set, 0, nullptr);
    VkPipeline boundPipeline = VK_NULL_HANDLE;
    const GpuGeometry* boundGeometry = nullptr;
    VkDescriptorSet boundDescriptor{}, boundTable{};
    VkCullModeFlags boundCull = VK_CULL_MODE_FLAG_BITS_MAX_ENUM;
    VkFrontFace boundWinding = VK_FRONT_FACE_MAX_ENUM;
    int velocityIndex = 0;
    while (!draws.empty())
    {
        const auto& item = draws.front();
        const auto& renderable = *item.renderable;
        // Only the camera queue has indirect batches. Shadow queues stay direct.
        const auto count = forward ? item.forwardCount : item.depthCount;
        const bool indirect = count != 0;
        const bool bindless = bindlessPipelines && indirect && renderable.supportsBindless();
        const auto& instance = *renderable.instance;
        const auto& primitive = *renderable.primitive;
        const auto& model = *instance.gpu;
        const bool depthOnly = opaqueDepth && renderable.alphaMode == AlphaMode::Opaque &&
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
        else if (type == PipelineType::Mesh &&
                 !instance.materials[primitive.materialIndex].gpuIndex)
            pipeline = renderable.alphaMode == AlphaMode::Mask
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
        const auto index = type == PipelineType::Velocity ? velocityIndex++ : shadowView;
        const auto constants =
            drawConstants(renderable, type, index, indirect, bindless, settings_);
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
            const auto compact = forward ? item.forwardCompact : item.depthCompact;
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
