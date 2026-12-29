#include "fullscreen.slang"
#include "scene.slang"
#include "screen_space.slang"

[[vk::binding(0, 0)]] Sampler2D cameraDepth;
[[vk::binding(2, 0)]] Sampler2D normalRoughness;
[[vk::binding(3, 0)]] Sampler2D hiZ;
[[vk::binding(4, 0)]] Sampler2D previousHdr;

static const int SsrMaxSteps = 48;

// A four-sample run spans at most three strides. With four strides per tile
// or more, the 2x2 tiles around the midpoint cover every sample in the run.
bool canSkipDepth(float2 midpoint, float2 invTiles, float farZ)
{
    const float4 depths = hiZ.GatherRed(midpoint * invTiles / HIZ_TILE_SIZE);
    const float nearest = max(max(depths.x, depths.y), max(depths.z, depths.w));
    return nearest == 0.0 || farZ < linearizeDepth(nearest, scene.cameraProjection);
}

// Screen-space DDA. Return the distance along the world-space ray, or zero on a miss.
float traceScreenRay(float3 origin, float3 direction, out float budgetFade)
{
    budgetFade = 0.0;
    const float4 start = mul(scene.viewProjection, float4(origin, 1.0));
    const float4 delta = mul(scene.viewProjection, float4(direction, 0.0));
    const float nearPlane = linearizeDepth(1.0, scene.cameraProjection);
    if (start.w <= nearPlane)
        return 0.0;

    float distance = scene.ssrParams.z;
    if (start.w + delta.w * distance < nearPlane)
        distance = (nearPlane - start.w) / delta.w;
    const float4 end = start + delta * distance;

    uint width, height, levels;
    cameraDepth.GetDimensions(0, width, height, levels);
    const float2 size = float2(width, height);
    const float2 pixel = screenUV(start) * size;
    const float2 span = screenUV(end) * size - pixel;
    const float major = max(abs(span.x), abs(span.y));
    const float stride = scene.ssrParams.w;
    if (major < stride)
        return 0.0;

    // Both 1/w and distance/w interpolate linearly along the projected segment.
    // Compare each step's entire depth interval against the depth texel's thickness.
    const float step = stride / major;
    const float k0 = rcp(start.w), k1 = rcp(end.w);
    float previousZ = rcp(lerp(k0, k1, 0.5 * step));
    const float2 invTiles = rcp(ceil(size / HIZ_TILE_SIZE));

    // Process four adjacent DDA samples together so their loads can overlap.
    [loop]
    for (int i = 1; i <= SsrMaxSteps; i += 4)
    {
        const float4 t = (i + float4(0, 1, 2, 3)) * step;
        const float2 first = pixel + span * t.x;
        if (t.x > 1.0 || any(first < 0.0) || any(first >= size))
            break;

        const float4 nextZ = rcp(lerp(k0, k1, min(t + 0.5 * step, 1.0)));
        // Trace the first four steps directly. Hi-Z can only rule out hits.
        const float2 last = pixel + span * t.w;
        if (i > 4 && 4.0 * stride <= HIZ_TILE_SIZE &&
            canSkipDepth((first + last) * 0.5, invTiles, max(previousZ, nextZ.w)))
        {
            previousZ = nextZ.w;
            continue;
        }

        float4 sceneZ;
        [ForceUnroll]
        for (int j = 0; j < 4; ++j)
        {
            const float2 p = pixel + span * t[j];
            const int2 texel = int2(clamp(p, 0.0, size - 1.0));
            const float raw = cameraDepth.Load(int3(texel, 0)).r;
            sceneZ[j] = linearizeDepth(raw, scene.cameraProjection);
        }
        const float4 startZ = float4(previousZ, nextZ.xyz);
        const bool4 hits = (sceneZ > 0.0) & (max(startZ, nextZ) >= sceneZ) &
                           (min(startZ, nextZ) <= sceneZ + scene.ssrParams.x);
        if (any(hits))
        {
            // Resolve the first intersection in the original DDA order.
            const int j = hits.x ? 0 : hits.y ? 1 : hits.z ? 2 : 3;
            const float2 p = pixel + span * t[j];
            if (t[j] > 1.0 || any(p < 0.0) || any(p >= size))
                break;
            budgetFade = saturate(4.0 * (1.0 - float(i + j) / SsrMaxSteps));
            return distance * t[j] * k1 / lerp(k0, k1, t[j]);
        }
        previousZ = nextZ.w;
    }
    return 0.0;
}

// Project the GGX reflection cone onto the history image. Linear blits double the
// texel footprint per mip, so each doubling of the projected radius adds one LOD.
float reflectionLod(float roughness, float rayDistance, float hitDepth)
{
    uint width, height, levels;
    previousHdr.GetDimensions(0, width, height, levels);
    const float focalPixels = 0.5 * height / scene.cameraProjection.y;
    const float alpha = roughness * roughness;
    const float radius = alpha * rayDistance * focalPixels / hitDepth;
    return clamp(log2(max(radius, 1.0)), 0.0, float(levels - 1));
}

// Premultiply radiance by confidence so misses contribute no color during upsampling.
float4 screenReflection(float3 position, float3 direction, float roughness)
{
    const float3 origin = position + direction * scene.ssrParams.y;
    float budgetFade;
    const float distance = traceScreenRay(origin, direction, budgetFade);
    if (distance <= 0.0)
        return 0.0;

    const float3 hit = origin + direction * distance;
    const float4 clip = mul(scene.previousViewProjection, float4(hit, 1.0));
    if (clip.w <= 0.0 || clip.z < 0.0 || clip.z > clip.w || any(abs(clip.xy) >= clip.w))
        return 0.0;

    const float2 uv = screenUV(clip) + scene.previousJitter;
    const float2 edge = max(12.0 * abs(uv - 0.5) - 5.0, 0.0);
    float confidence = budgetFade * saturate(1.0 - dot(edge, edge));
    confidence *= saturate(4.0 * (1.0 - distance / scene.ssrParams.z));
    confidence *= 1.0 + min(0.0, dot(direction, scene.cameraDepth.xyz));
    // The color pyramid blurs radiance but cannot blur the hit mask. Favor IBL
    // progressively as a single ray becomes less representative of the GGX lobe.
    confidence *= 1.0 - smoothstep(0.2, SsrRoughnessLimit, roughness);
    const float lod = reflectionLod(roughness, distance, clip.w);
    return float4(previousHdr.SampleLevel(uv, lod).rgb * confidence, confidence);
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target0
{
    const int3 texel = int3(int2(input.position.xy), 0);
    const float4 surface = normalRoughness.Load(texel);
    const float depth = cameraDepth.Load(texel).r;
    if (depth == 0.0 || surface.w == 0.0 || surface.w >= SsrRoughnessLimit)
        return 0.0;

    const float4 world = mul(scene.worldFromClip, float4(input.uv * 2.0 - 1.0, depth, 1.0));
    const float3 position = world.xyz / world.w;
    const float3 incident = normalize(position - scene.cameraPosition.xyz);
    return screenReflection(position, reflect(incident, normalize(surface.xyz)), surface.w);
}
