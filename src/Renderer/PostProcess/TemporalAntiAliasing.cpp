#include "Renderer/RenderPipeline.h"

FrameGraph::Texture RenderPipeline::addTemporalAA(FrameGraph& graph, FrameGraph::Texture color,
                                                  FrameGraph::Texture depth, bool historyValid)
{
    using Usage = FrameGraph::Usage;
    // On a cut the shader ignores history. Bind the current color instead of an undefined image.
    const auto previous = historyValid ? graph.importTexture("Previous TAA", history_.previousTaa(),
                                                             Usage::FragmentSample)
                                       : color;
    const auto output = graph.importTexture("Resolved HDR", history_.currentTaa(), Usage::Discard);
    auto& pass = graph.addPass(
        "TAA",
        [this, &graph, color, depth, previous, output]
        {
            const auto set = descriptors().taa;
            writeSampledImage(set, 0, graph.image(depth).view, shadowSampler_);
            writeSampledImage(set, 2, graph.image(color).view, clampSampler_);
            writeSampledImage(set, 4, graph.image(previous).view, clampSampler_);
            recordFullscreen(pipelines_.taaPipeline, pipelines_.temporalPipelineLayout, set,
                             graph.image(output).view, sceneExtent_);
        });
    pass.read(color).read(depth).write(output);
    if (historyValid)
        pass.read(previous);
    return output;
}
