#include "scene.slang"
#include "fullscreen.slang"
#include "screen_space.slang"

[[vk::binding(0, 0)]] Sampler2D sceneDepth;
[[vk::binding(2, 0)]] Sampler2D currentColor;
[[vk::binding(3, 0)]] Sampler2D motionVectors;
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

// xy: current minus previous UV, z: expected previous depth, w: invalid (-1), static (0), moving (1).
float4 motionAt(int2 pixel, float2 uv, float depth)
{
    if (scene.taaHistoryValid == 0)
        return float4(0, 0, 0, -1);
    if (scene.motionOffsets.x != 0)
    {
        const float4 motion = motionVectors.Load(int3(pixel, 0));
        if (motion.a != 0.0)
            return motion;
    }

    // The depth sample is at a jittered pixel. Remove the raster offset before unprojection.
    const float2 stable = uv - scene.jitter;
    const float4 world = mul(scene.worldFromClip, float4(stable * 2.0 - 1.0, depth, 1.0));
    const float4 prev = mul(scene.previousViewProjection, world);
    if (prev.w <= 0.0 || (depth > 0.0 && (prev.z < 0.0 || prev.z > prev.w)))
        return float4(0, 0, 0, -1);
    return float4(stable - screenUV(prev), depth == 0.0 ? 0.0 : prev.z / prev.w, 0);
}

float3 velocityColor(float2 pixels)
{
    const float speed = length(pixels);
    if (speed < 0.01)
        return 0.0;
    const float angle = atan2(pixels.y, pixels.x);
    return (0.5 + 0.5 * cos(angle + float3(0, -2.0944, 2.0944))) * saturate(sqrt(speed / 12.0));
}

// History RGB is filtered, but alpha stores a single raw depth sample. Never interpolate it.
float disocclusion(float2 historyUV, float expected, float speed, bool moving, int2 size)
{
    const float2 depthUV = historyUV + scene.previousJitter - scene.jitter;
    const int2 pixel = clamp(int2(depthUV * size), int2(0), size - 1);
    const float old = previousColor.Load(int3(pixel, 0)).a;
    // A static silhouette can alternate between a clear pixel and a thin object due to
    // jitter alone. A negative previous depth flags moving geometry that may have left.
    if (!moving && old >= 0.0 && speed < 0.05)
        return 0.0;
    // Relative error accommodates half precision. At silhouettes a subpixel change of
    // sample position can cross an edge even when neither the camera nor the object moves.
    const float tolerance = max(0.01 * expected, 1e-6);
    float error = abs(abs(old) - expected);
    if (error > tolerance && speed < 1.0 && (moving || old >= 0.0))
    {
        const int2 direction = int2(sign(depthUV * size - (float2(pixel) + 0.5)));
        const int2 other = clamp(pixel + direction, int2(0), size - 1);
        const float x = previousColor.Load(int3(other.x, pixel.y, 0)).a;
        const float y = previousColor.Load(int3(pixel.x, other.y, 0)).a;
        const float corner = previousColor.Load(int3(other, 0)).a;
        const float3 delta = abs(expected - abs(float3(x, y, corner)));
        const float nearest = min(error, min(delta.x, min(delta.y, delta.z)));
        error = lerp(nearest, error, smoothstep(0.25, 1.0, speed));
    }
    return smoothstep(tolerance, 3.0 * tolerance, error);
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target0
{
    uint width, height, levels;
    currentColor.GetDimensions(0, width, height, levels);
    const int2 size = int2(width, height);
    const int2 pixel = int2(input.position.xy);
    const float2 jitter = scene.jitter * float2(size);

    const float depth = sceneDepth.Load(int3(pixel, 0)).r;
    const float4 motion = motionAt(pixel, input.uv, depth);
    const float2 pixels = motion.xy * float2(size);
    if (scene.debugView == DebugView::Velocity)
        return float4(depth > 0.0 ? velocityColor(pixels) : 0.0, depth);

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

    const float2 historyUV = input.uv - motion.xy;
    if (motion.w >= 0.0 && all(historyUV > 0.0) && all(historyUV < 1.0))
    {
        const float speed = length(pixels);
        const float rejection = disocclusion(historyUV, motion.z, speed, motion.w > 0.0, size);
        const float response = lerp(0.12, 0.35, smoothstep(0.5, 16.0, speed));
        const float3 history = compressHdr(previousColor.SampleLevel(historyUV, 0.0).rgb);
        const float3 clipped = fromYCoCg(clamp(toYCoCg(history), low, high));
        result = lerp(clamp(clipped, 0.0, rgbMax), result, lerp(response, 1.0, rejection));
    }
    return float4(expandHdr(result), motion.w > 0.0 ? -depth : depth);
}
