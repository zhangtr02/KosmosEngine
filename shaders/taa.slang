#include "scene.slang"
#include "fullscreen.slang"
#include "screen_space.slang"

[[vk::binding(0, 0)]] Sampler2D sceneDepth;
[[vk::binding(2, 0)]] Sampler2D currentColor;
[[vk::binding(4, 0)]] Sampler2D previousColor;

// Both frames use the same scale. The history texture always stores scene-linear HDR.
float3 compressHdr(float3 color)
{
    const float3 c = max(color, 0.0) * scene.lighting.y;
    return c / (1.0 + max(c.r, max(c.g, c.b)));
}

float3 expandHdr(float3 c)
{
    const float scale = max(1.0 - max(c.r, max(c.g, c.b)), 1e-6);
    return min(c / (scale * max(scene.lighting.y, 1e-10)), 65504.0);
}

float3 toYCoCg(float3 c)
{
    return float3(dot(c, float3(0.25, 0.5, 0.25)), 0.5 * (c.r - c.b),
                  dot(c, float3(-0.25, 0.5, -0.25)));
}

float3 fromYCoCg(float3 c)
{
    return float3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target0
{
    uint width, height, levels;
    currentColor.GetDimensions(0, width, height, levels);
    const int2 size = int2(width, height);
    const int2 pixel = int2(input.position.xy);
    const float2 jitter = scene.jitter * float2(size);

    // Reconstruct a stable pixel center and collect the clipping box from the same nine taps.
    float3 low = 1.0, high = -1.0, rgbMax = 0.0;
    float3 sum = 0.0;
    float total = 0.0;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            const int2 offset = int2(x, y);
            const int2 tap = clamp(pixel + offset, int2(0), size - 1);
            const float3 color = compressHdr(currentColor.Load(int3(tap, 0)).rgb);
            const float3 value = toYCoCg(color);
            low = min(low, value);
            high = max(high, value);
            rgbMax = max(rgbMax, color);
            const float2 d = float2(offset) - jitter;
            const float weight = exp2(-3.5 * dot(d, d));
            sum += weight * color;
            total += weight;
        }
    }
    float3 result = sum / total;

    // Depth comes from jittered Forward. Reproject the stable output center using its depth.
    // The resolved history is already unjittered, unlike the raw SSR history.
    if (scene.taaHistoryValid != 0)
    {
        const float depth = sceneDepth.Load(int3(pixel, 0)).r;
        const float4 world = mul(scene.worldFromClip, float4(input.uv * 2.0 - 1.0, depth, 1.0));
        const float4 prev = mul(scene.previousViewProjection, world);
        if (prev.w > 0.0 && all(abs(prev.xy) < prev.w) && prev.z >= 0.0 && prev.z <= prev.w)
        {
            const float3 history = compressHdr(previousColor.SampleLevel(screenUV(prev), 0.0).rgb);
            const float3 clipped = fromYCoCg(clamp(toYCoCg(history), low, high));
            // Bound out-of-gamut corners before reversing HDR compression.
            result = lerp(clamp(clipped, 0.0, rgbMax), result, 0.12);
        }
    }
    return float4(expandHdr(result), 1.0);
}
