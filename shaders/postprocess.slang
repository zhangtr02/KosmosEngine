#include "scene.slang"
#include "fullscreen.slang"

[[vk::binding(0, 0)]] Sampler2D hdrScene;
[[vk::binding(2, 0)]] Sampler2D bloomMap;
[[vk::binding(3, 0)]] Sampler2D selectionMask;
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
    float3 radiance = hdrScene.Sample(input.uv).rgb;
    if (scene.lighting.w > 0.0)
        radiance += bloomMap.Sample(input.uv).rgb * scene.lighting.w;
    float3 color = applyColorGrading(radiance * scene.lighting.y);
    const float2 pixel = 1.5 * float2(ddx(input.uv.x), ddy(input.uv.y));
    const float coverage = scene.renderOptions.y != 0 ? selectionMask.SampleLevel(input.uv, 0.0).r
                                                       : 0.0;
    if (coverage > 0.0)
    {
        const float2 x = float2(pixel.x, 0.0);
        const float2 y = float2(0.0, pixel.y);
        const float neighbors = min(
            min(selectionMask.SampleLevel(input.uv - x, 0.0).r,
                selectionMask.SampleLevel(input.uv + x, 0.0).r),
            min(selectionMask.SampleLevel(input.uv - y, 0.0).r,
                selectionMask.SampleLevel(input.uv + y, 0.0).r));
        color = lerp(color, float3(1.0, 0.38, 0.045), saturate(coverage - neighbors));
    }
    return float4(color, 1.0);
}
