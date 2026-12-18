#pragma once

static const float SsrRoughnessLimit = sqrt(0.5);

// Joint bilateral upsampling for half-resolution screen-space effects.
float depthWeight(float2 fraction, int2 offset, float deltaZ, float sigma)
{
    const float2 weight = select(offset == 1, fraction, 1.0 - fraction);
    const float dz = deltaZ / sigma;
    return weight.x * weight.y * saturate(1.0 - dz * dz);
}

// Vulkan projection already includes the Y flip. Clip W is positive view depth.
float2 screenUV(float4 clip)
{
    return clip.xy / clip.w * 0.5 + 0.5;
}

// Reversed Z stores p.w / viewDepth - p.z. Zero is the cleared background.
float linearizeDepth(float depth, float4 p)
{
    return depth > 0.0 ? p.w / (depth + p.z) : 0.0;
}

// Camera space with +Y down and positive distance along +Z.
float3 reconstructViewPosition(float2 uv, float depth, float4 p)
{
    return float3((2.0 * uv - 1.0) * p.xy, 1.0) * linearizeDepth(depth, p);
}
