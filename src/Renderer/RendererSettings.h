#pragma once

#include <cstdint>

enum class AntiAliasing
{
    Off,
    Msaa2x,
    Msaa4x,
    Taa
};

constexpr uint32_t sampleCount(AntiAliasing mode)
{
    return mode == AntiAliasing::Msaa4x ? 4 : mode == AntiAliasing::Msaa2x ? 2 : 1;
}

constexpr const char* antiAliasingName(AntiAliasing mode)
{
    switch (mode)
    {
    case AntiAliasing::Off:
        return "Off";
    case AntiAliasing::Msaa2x:
        return "MSAA 2x";
    case AntiAliasing::Msaa4x:
        return "MSAA 4x";
    case AntiAliasing::Taa:
        return "TAA";
    }
    return "Unknown";
}

// Renderer tuning and device options stay local when switching scenes.
struct RendererSettings
{
    float bloomStrength = 0.05f;
    float bloomThreshold = 1.0f;
    float diffuseIblStrength = 1.0f;
    float specularIblStrength = 1.0f;
    float ssrThickness = 0.1f;       // View-space depth tolerance.
    float ssrBias = 0.01f;           // World-space offset along the reflection ray.
    float ssrMaxDistance = 3.0f;     // World units.
    float ssrStride = 2.0f;          // Camera depth texels.
    float shadowBias = 0.001f;       // World-space distance.
    float shadowNormalBias = 1.0f;   // Multiple of a shadow texel at the receiver.
    float shadowSplitLambda = 0.8f;  // Uniform (0) to logarithmic (1).
    float emissiveStrength = 1.0f;   // Global multiplier on the authored material emission.
    float shadowFilterRadius = 1.0f; // Approximate shadow-map texels.
    AntiAliasing antiAliasing = AntiAliasing::Off;
    bool diffuseIbl = true;
    bool specularIbl = true;
    bool ambientOcclusion = true;
    bool shadowPcf = true;
    bool gpuDriven = false;
    bool emissive = true;
};
