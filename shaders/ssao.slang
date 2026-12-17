#include "fullscreen.slang"

// First pass reads camera depth. The two blur passes read (visibility, view depth).
[[vk::binding(0, 0)]] Sampler2D source;
struct Parameters
{
    float4 filter; // Inverse focal lengths and depth coefficients, or blur step in XY.
};
[[vk::push_constant]] ConstantBuffer<Parameters> parameters;

// Camera space with +Y down and positive distance along +Z.
float3 viewPosition(float2 uv)
{
    const float4 p = parameters.filter;
    const float depth = source.SampleLevel(uv, 0.0).r;
    // Reversed Z stores p.w / viewDistance - p.z. Zero is the cleared background.
    const float z = depth > 0.0 ? p.w / (depth + p.z) : 0.0;
    return float3((2.0 * uv - 1.0) * p.xy, 1.0) * z;
}

// Prefer the neighbor on the same surface at silhouettes.
float3 tangentAt(float2 uv, float2 step, float3 center)
{
    const float3 a = viewPosition(uv - step);
    const float3 b = viewPosition(uv + step);
    if (a.z == 0.0 && b.z == 0.0)
        return 0.0;
    return b.z == 0.0 || (a.z > 0.0 && abs(a.z - center.z) < abs(b.z - center.z))
        ? center - a : b - center;
}

float2 estimateVisibility(float2 uv, float2 pixel)
{
    const float3 center = viewPosition(uv);
    if (center.z == 0.0)
        return float2(1.0, 0.0);

    uint width, height, levels;
    source.GetDimensions(0, width, height, levels);
    const float2 texel = 1.0 / float2(width, height);
    const float3 dx = tangentAt(uv, float2(texel.x, 0), center);
    const float3 dy = tangentAt(uv, float2(0, texel.y), center);
    const float3 n = cross(dy, dx);
    const float3 normal = n * rsqrt(max(dot(n, n), 1e-30));

    // Scalable Ambient Obscurance. Limit the footprint for very close objects.
    const float radius = min(0.3, 0.2 * center.z);
    const float peak = 0.1 * radius;
    const float bias = 0.0005 * center.z;
    const float pixelRadius = radius / (2.0 * center.z * parameters.filter.y * texel.y);
    const float noise = frac(52.982 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
    const float tau = 6.2831853;
    const int sampleCount = 12;
    float sum = 0.0;
    for (int i = 0; i < sampleCount; ++i)
    {
        const float t = (float(i) + 0.5) / sampleCount;
        const float angle = tau * (noise + 5.0 * t);
        const float2 offset = round(float2(cos(angle), sin(angle)) * max(1.0, t * t * pixelRadius));
        const float3 samplePos = viewPosition(uv + offset * texel);
        const float3 v = samplePos - center;
        const float d2 = dot(v, v);
        const float falloff = saturate(1.0 - d2 / (radius * radius));
        if (samplePos.z > 0.0)
            sum += falloff * falloff * max(dot(normal, v) - bias, 0.0) / (d2 + peak * peak);
    }
    const float visibility = saturate(1.0 - sqrt(sum * tau * peak / sampleCount));
    return float2(visibility * visibility, min(center.z, 65504.0));
}

float2 bilateralBlur(float2 uv, float2 step)
{
    const float2 center = source.SampleLevel(uv, 0.0).rg;
    const float sigma = clamp(0.02 * center.y, 0.0001, 0.06);
    float sum = center.x;
    float total = 1.0;
    for (int i = -3; i <= 3; ++i)
    {
        if (i == 0)
            continue;
        const float2 tap = source.SampleLevel(uv + float(i) * step, 0.0).rg;
        const float dz = (tap.y - center.y) / sigma;
        const float weight = exp(-0.5 * (float(i * i) / 4.0 + dz * dz));
        sum += tap.x * weight;
        total += weight;
    }
    return float2(sum / total, center.y);
}

[shader("fragment")]
float2 fragmentMain(VertexOutput input) : SV_Target0
{
    if (parameters.filter.w > 0.0)
        return estimateVisibility(input.uv, input.position.xy);
    return bilateralBlur(input.uv, parameters.filter.xy);
}
