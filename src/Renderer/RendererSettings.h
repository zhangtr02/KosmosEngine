#pragma once

#include <cstdint>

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
    uint32_t msaaSamples = 1;        // 1 disables MSAA. Initialized from device capabilities.
    bool diffuseIbl = true;
    bool specularIbl = true;
    bool ambientOcclusion = true;
    bool shadowPcf = true;
    bool gpuDriven = false;
    bool emissive = true;
};
