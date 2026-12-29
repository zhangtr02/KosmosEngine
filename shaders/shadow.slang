#pragma once

[[vk::binding(9, 0)]] Sampler2DArray shadowMap;
[[vk::binding(11, 0)]] SamplerCube pointShadowMap;
[[vk::binding(12, 0)]] Sampler2D spotShadowMap;

float localShadowCompare(float3 direction, float depth)
{
    const float far = scene.localShadowProjection.z;
    if (depth >= far)
        return 1.0;
    float closest;
    if (scene.localShadowProjection.x != 0.0)
    {
        // A direction (w = 0) removes view translation; XY/W gives its shadow-map UV.
        const float4 projected = mul(scene.spotViewProjection, float4(direction, 0.0));
        if (projected.w <= 0.0)
            return 1.0;
        const float2 uv = projected.xy / projected.w * 0.5 + 0.5;
        if (any(uv < 0.0) || any(uv > 1.0))
            return 1.0;
        closest = spotShadowMap.SampleLevel(uv, 0.0).r;
    }
    else
        closest = pointShadowMap.SampleLevel(direction, 0.0).r;
    return depth <= closest * far ? 1.0 : 0.0;
}

float localShadowVisibility(float3 fromLight, float nDotL, float3 geometricNormal)
{
    uint width, height, levels;
    if (scene.localShadowProjection.x != 0.0)
        spotShadowMap.GetDimensions(0, width, height, levels);
    else
        pointShadowMap.GetDimensions(0, width, height, levels);
    const float angularTexel = 2.0 / float(width) *
                              (scene.localShadowProjection.x != 0.0 ? scene.localShadowProjection.y : 1.0);
    const float normalBias = scene.shadowParams.y * angularTexel * length(fromLight) *
                             sqrt(saturate(1.0 - nDotL * nDotL));
    fromLight += normalBias * geometricNormal;
    const float distance = length(fromLight);
    const float bias = scene.localShadowParams.y;
    const float filterRadius = scene.shadowParams.z;
    if (filterRadius <= 0.0)
        return localShadowCompare(fromLight, distance - bias);
    const float3 direction = fromLight / distance;
    const float3 up = abs(direction.z) < 0.999 ? float3(0, 0, 1) : float3(0, 1, 0);
    const float3 tangent = normalize(cross(up, direction));
    const float3 bitangent = cross(direction, tangent);
    const float radius = angularTexel * filterRadius;
    // Center + eight disk directions; sample vectors can cross cube face boundaries.
    const float2 offsets[9] = {float2(0, 0), float2(1, 0), float2(-1, 0),
        float2(0, 1), float2(0, -1), float2(0.70710678, 0.70710678),
        float2(-0.70710678, 0.70710678), float2(0.70710678, -0.70710678),
        float2(-0.70710678, -0.70710678)};
    float visibility = 0.0;
    const float plane = dot(geometricNormal, direction);
    for (uint i = 0; i < 9; ++i)
    {
        const float3 sampleDirection =
            direction + radius * (tangent * offsets[i].x + bitangent * offsets[i].y);
        // Compare against the local receiver plane, avoiding filter-induced slope acne.
        const float projected = dot(geometricNormal, normalize(sampleDirection));
        const float sampleDistance =
            plane * projected > 1e-6 ? distance * plane / projected : distance;
        visibility += localShadowCompare(sampleDirection, sampleDistance - bias);
    }
    return visibility / 9.0;
}

// The cascade count is the sentinel for receivers beyond the shadow distance.
uint selectCascade(float viewDepth)
{
    uint cascade = 0;
    while (cascade + 1 < scene.renderOptions.z && viewDepth > scene.cascadeEnds[cascade])
        ++cascade;
    return viewDepth > scene.cascadeEnds[cascade] ? scene.renderOptions.z : cascade;
}

float shadowVisibility(float3 worldPosition, float nDotL, float3 geometricNormal)
{
    const float viewDepth = dot(scene.cameraDepth, float4(worldPosition, 1.0));
    const uint cascade = selectCascade(viewDepth);
    if (cascade >= scene.renderOptions.z)
        return 1.0;
    const float filterRadius = scene.shadowParams.z;
    // Scale the normal offset in world-space texels for this cascade.
    const float normalBias = scene.shadowParams.y * scene.cascadeTexelSize[cascade] *
                             sqrt(2.0 * saturate(1.0 - nDotL * nDotL));
    const float4 receiver = float4(worldPosition + normalBias * geometricNormal, 1.0);
    const float4 lightPosition = mul(scene.directionalViewProjections[cascade], receiver);
    if (lightPosition.w <= 0.0)
        return 1.0;
    const float3 position = lightPosition.xyz / lightPosition.w;
    const float2 uv = position.xy * 0.5 + 0.5;
    if (position.z < 0.0 || position.z > 1.0 || any(uv < 0.0) || any(uv > 1.0))
        return 1.0;
    uint width, height, layers, levels;
    shadowMap.GetDimensions(0, width, height, layers, levels);
    const float2 step = filterRadius / float2(width, height);
    const float depth = position.z - scene.cascadeBias[cascade];
    const int halfWidth = filterRadius > 0.0 ? 1 : 0;
    float visibility = 0.0;
    for (int y = -halfWidth; y <= halfWidth; ++y)
        for (int x = -halfWidth; x <= halfWidth; ++x)
        {
            const float3 samplePosition = float3(uv + float2(x, y) * step, cascade);
            const float closest = shadowMap.SampleLevel(samplePosition, 0.0).r;
            visibility += depth <= closest ? 1.0 : 0.0;
        }
    visibility /= float((2 * halfWidth + 1) * (2 * halfWidth + 1));
    if (scene.shadowParams.w > 0.0)
    {
        const float normalizedDepth = viewDepth / scene.shadowParams.w;
        visibility = lerp(1.0, visibility, saturate(5.0 * (1.0 - normalizedDepth * normalizedDepth)));
    }
    return visibility;
}
