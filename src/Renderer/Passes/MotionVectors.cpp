#include "Renderer/RenderPipeline.h"
#include <algorithm>

std::vector<glm::mat4> RenderPipeline::prepareMotion(PreparedFrame& prepared)
{
    auto& scene = prepared.scene;
    const auto previous = history_.previousInstances();
    std::vector<glm::mat4> models;
    if (!scene.taaHistoryValid)
        return {};

    // Skip the whole draw list for static scenes (one model may have thousands of nodes).
    const auto unchanged = [](const PreparedInstance& item, const PreviousInstance& old)
    {
        const auto& instance = *item.source;
        return old.transform == instance.transform &&
               old.revision == (instance.pose ? instance.pose->revision : 0);
    };
    if (std::ranges::equal(prepared.instances, previous, unchanged))
        return {};

    // FrameHistory verified the complete ordered (model, object, variant) list.
    // Use direct draws even for indirect candidates. Forward depth handles occlusion.
    const auto collect = [&](const DrawItem& draw)
    {
        const auto& item = *draw.renderable;
        const auto& instance = *item.instance->source;
        const auto& old = previous[item.instance - prepared.instances.data()];
        const auto revision = instance.pose ? instance.pose->revision : 0;
        if (unchanged(*item.instance, old))
            return;

        const auto& primitive = *item.primitive;
        const auto node = primitive.node;
        const bool skinned = primitive.skin != noSkin;
        const bool visible =
            old.revision ? old.visibility[node] : instance.model.scene->restVisibility[node];
        const auto& world = old.revision ? old.nodes : instance.model.scene->restWorld;
        const auto model = skinned ? old.transform : old.transform * world[node];
        const bool deformed = (skinned || primitive.morphCount) && revision != old.revision;
        if (visible && !deformed && model == item.transform)
            return;

        // A newly visible node has no valid previous clip position (w = 0).
        prepared.moving.push_back({&item});
        models.push_back(visible ? model : glm::mat4(0.0f));
    };
    for (const auto& draw : prepared.draws.opaque)
        collect(draw);
    for (const auto& draw : prepared.draws.transmissive)
        collect(draw);

    if (!models.empty())
    {
        if (!pipelines_.velocityPipelines.front())
            createPipeline(PipelineType::Velocity);
        scene.motionOffsets = {2 * prepared.jointCount, prepared.jointCount, prepared.morphCount,
                               0};
    }
    return models;
}

FrameGraph::Texture RenderPipeline::addMotionVectors(FrameGraph& graph, FrameGraph::Texture depth,
                                                     const std::vector<DrawItem>& moving)
{
    if (moving.empty())
        return {};
    const auto velocity = graph.createTexture(
        "Motion vectors", {sceneExtent_, hdrFormat,
                           VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT});
    auto& pass = graph.addPass(
        "Velocity",
        [this, &graph, &moving, depth, velocity]
        {
            VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            color.imageView = graph.image(velocity).view;
            color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            VkRenderingAttachmentInfo surface{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            surface.imageView = graph.image(depth).view;
            surface.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
            surface.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            surface.storeOp = VK_ATTACHMENT_STORE_OP_NONE;
            VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
            rendering.renderArea.extent = sceneExtent_;
            rendering.layerCount = 1;
            rendering.colorAttachmentCount = 1;
            rendering.pColorAttachments = &color;
            rendering.pDepthAttachment = &surface;
            const auto command = frame().command;
            const VkViewport viewport{0, 0, float(sceneExtent_.width), float(sceneExtent_.height),
                                      0, 1};
            vkCmdBeginRendering(command, &rendering);
            vkCmdSetViewport(command, 0, 1, &viewport);
            vkCmdSetScissor(command, 0, 1, &rendering.renderArea);
            geometry_.record(moving, PipelineType::Velocity);
            vkCmdEndRendering(command);
        });
    pass.read(depth, FrameGraph::Usage::DepthReadOnly).write(velocity);
    return velocity;
}
