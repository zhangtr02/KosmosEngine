// Diagnostic colors are linear. The sRGB swapchain encodes them once.
float3 objectColor(uint id)
{
    if (id == 0)
        return 0.0;
    const uint bits = id * 0x9e3779b9u;
    return 0.12 + 0.88 * float3(bits & 255, (bits >> 8) & 255, (bits >> 16) & 255) / 255.0;
}

#ifdef GEOMETRY_PASS
float3 cascadeColor(float viewDepth)
{
    if (scene.shadowParams.x == 0.0)
        return 0.18;
    const uint cascade = selectCascade(viewDepth);
    if (cascade >= scene.renderOptions.z)
        return 0.18;
    const float3 colors[4] = {float3(0.05, 0.8, 0.2), float3(0.06, 0.3, 1.0),
                              float3(1.0, 0.78, 0.03), float3(1.0, 0.08, 0.04)};
    return colors[cascade];
}

// Candidate local lights in this cluster, including lights with unlimited range.
float3 lightCountColor(uint count)
{
    if (count == 0) return 0.0;
    if (count <= 4) return float3(0.03, 0.15, 1.0);
    if (count <= 8) return float3(0.03, 0.85, 0.15);
    if (count <= 16) return float3(1.0, 0.9, 0.02);
    if (count <= 32) return float3(1.0, 0.28, 0.01);
    return float3(1.0, 0.02, 0.01);
}

float3 visualizeSurface(Surface surface, float3 faceNormal, float3 emissive, float ao,
                        float2 uv, float2 pixel, float3 worldPosition)
{
    const float depth = dot(scene.cameraDepth, float4(worldPosition, 1.0));
    switch (scene.debugView)
    {
        case DebugView::BaseColor: return surface.color;
        case DebugView::WorldNormal: return surface.normal * 0.5 + 0.5;
        case DebugView::GeometricNormal: return faceNormal * 0.5 + 0.5;
        case DebugView::Roughness: return surface.roughness;
        case DebugView::Metallic: return surface.metallic;
        case DebugView::MaterialAO: return ao;
        case DebugView::Emissive: return emissive;
        case DebugView::UV: return float3(frac(uv), 0.0);
        case DebugView::LinearDepth: return log2(1.0 + depth) / log2(1.0 + scene.farPlane);
        case DebugView::ShadowCascades: return cascadeColor(depth);
        case DebugView::ShadowVisibility:
        {
            if (scene.shadowParams.x == 0.0)
                return 1.0;
            const float nDotL = saturate(dot(faceNormal, -scene.directional.directionType.xyz));
            return shadowVisibility(worldPosition, nDotL, faceNormal);
        }
        case DebugView::LightCount: return lightCountColor(getLightList(pixel, worldPosition).count);
        default: return 0.0;
    }
}
#endif
