#include "scene.slang"
#include "fullscreen.slang"
#include "debug.slang"

[[vk::binding(0, 0)]] Sampler2D hdrScene;
[[vk::binding(2, 0)]] Sampler2D effectMap; // Bloom or a debug preview, never both.
[[vk::binding(3, 0)]] Texture2D<uint> objectIds;
[[vk::binding(4, 0)]] Sampler3D colorLut;

float3 applyColorGrading(float3 exposed)
{
    // Inverse of the logarithmic grid in ColorGrading::makeLut. Sample texel centers.
    float3 coord = saturate(log2(1.0 + 32.0 * max(exposed, 0.0)) / 11.0);
    uint size, height, depth, levels;
    colorLut.GetDimensions(0, size, height, depth, levels);
    float3 uvw = (coord * (size - 1) + 0.5) / size;
    // The LUT returns linear RGB. The sRGB attachment encodes it once.
    return colorLut.SampleLevel(uvw, 0.0).rgb;
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target0
{
    const DebugView mode = scene.debugView;
    if (mode == DebugView::ObjectID)
    {
        uint width, height;
        objectIds.GetDimensions(width, height);
        const int2 pixel = int2(input.uv * float2(width, height));
        return float4(objectColor(objectIds.Load(int3(pixel, 0))), 1.0);
    }
    if (mode == DebugView::SSAO)
    {
        const float visibility = scene.renderOptions.w != 0 ? effectMap.Sample(input.uv).r : 1.0;
        return float4(visibility.xxx, 1.0);
    }
    if (mode == DebugView::SSR || mode == DebugView::SSRConfidence)
    {
        // SSR has no valid previous frame immediately after a camera cut.
        const float4 hit = scene.ssrParams.z > 0.0 ? effectMap.Sample(input.uv) : 0.0;
        const float3 result = mode == DebugView::SSRConfidence ? hit.aaa
            : applyColorGrading(hit.rgb * scene.lighting.y);
        return float4(result, 1.0);
    }
    float3 radiance = hdrScene.Sample(input.uv).rgb;
    if (isSurfaceView(mode) || mode == DebugView::Velocity)
        return float4(radiance, 1.0);
    if (scene.lighting.w > 0.0)
        radiance += effectMap.Sample(input.uv).rgb * scene.lighting.w;
    float3 color = applyColorGrading(radiance * scene.lighting.y);
    const uint selected = scene.renderOptions.y;
    if (selected != 0)
    {
        uint width, height;
        objectIds.GetDimensions(width, height);
        const int2 p = int2(input.uv * float2(width, height));
        const int2 last = int2(width, height) - 1;
        if (objectIds.Load(int3(p, 0)) == selected &&
            (objectIds.Load(int3(max(p - int2(1, 0), 0), 0)) != selected ||
             objectIds.Load(int3(min(p + int2(1, 0), last), 0)) != selected ||
             objectIds.Load(int3(max(p - int2(0, 1), 0), 0)) != selected ||
             objectIds.Load(int3(min(p + int2(0, 1), last), 0)) != selected))
            color = float3(1.0, 0.38, 0.045);
    }
    return float4(color, 1.0);
}
