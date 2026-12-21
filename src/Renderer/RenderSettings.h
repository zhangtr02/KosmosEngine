#pragma once

#include "ColorGrading.h"
#include "Exposure.h"
#include <glm/vec3.hpp>

struct RenderSettings
{
    static constexpr int maxShadowCascades = 4;

    float verticalFovDegrees = 45.0f;
    ExposureSettings exposure;
    glm::vec3 sunDirection{0.65f, -1.0f, 0.15f}; // Light rays in environment space.
    glm::vec3 sunColor{0.955f, 0.828f, 0.768f};
    WhiteBalance whiteBalance;
    float bloomStrength = 0.05f;
    float bloomThreshold = 1.0f;
    float diffuseIblStrength = 1.0f;
    float specularIblStrength = 1.0f;
    float ssrThickness = 0.1f;      // View-space depth tolerance.
    float ssrBias = 0.01f;          // World-space offset along the reflection ray.
    float ssrMaxDistance = 3.0f;    // World units.
    float ssrStride = 2.0f;         // Camera depth texels.
    float shadowBias = 0.001f;      // World-space distance.
    float shadowNormalBias = 1.0f;  // Multiple of a shadow texel at the receiver.
    float shadowDistance = 0.0f;    // Directional shadow distance. Zero fits the scene.
    float shadowSplitLambda = 0.8f; // Uniform (0) to logarithmic (1).
    int shadowCascades = 4;
    float emissiveStrength = 1.0f;           // Global multiplier on the authored material emission.
    float sunIntensity = 100000.0f;          // Lux.
    float environmentIntensity = 6000.0f;    // Lux for an HDR sample of 1.
    float environmentRotationDegrees = 0.0f; // Yaw around world +Y.
    float shadowFilterRadius = 1.0f;         // Approximate shadow-map texels.
    bool bloom = true;
    bool diffuseIbl = true;
    bool specularIbl = true;
    bool ambientOcclusion = true;
    bool ssao = true;
    bool ssr = false;
    bool shadows = true;
    bool shadowPcf = true;
    bool msaa = true;
    bool gpuDriven = false;
    bool emissive = true;
};
