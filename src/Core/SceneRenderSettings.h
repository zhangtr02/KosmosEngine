#pragma once

#include <glm/vec3.hpp>

struct CameraPose
{
    glm::vec3 position;
    float yaw; // Degrees.
    float pitch;
    float nearPlane;
};

struct ExposureSettings
{
    bool automatic = true;
    float compensation = 0.0f; // Stops, applied only to automatic exposure.
    float aperture = 16.0f;
    float shutterSeconds = 1.0f / 125.0f;
    float iso = 100.0f;
    bool operator==(const ExposureSettings&) const = default;
};

struct WhiteBalance
{
    float temperature = 0.0f; // [-1, 1] from cool to warm.
    float tint = 0.0f;        // [-1, 1] from green to magenta.
    bool operator==(const WhiteBalance&) const = default;
};

// Visual settings shared by the scene file and the renderer.
struct SceneRenderSettings
{
    static constexpr int maxShadowCascades = 4;

    float verticalFovDegrees = 45.0f;
    ExposureSettings exposure;

    glm::vec3 sunDirection{0.6f, -1.0f, -0.8f}; // Light rays in environment space.
    glm::vec3 sunColor{1.0f, 0.956f, 0.908f};
    float sunIntensity = 100000.0f;          // Lux.
    float environmentIntensity = 30000.0f;   // Lux for an HDR sample of 1.
    float environmentRotationDegrees = 0.0f; // Yaw around world +Y.

    WhiteBalance whiteBalance;
    bool ssao = true;
    bool ssr = false;
    bool shadows = true;
    int shadowCascades = 4;
    float shadowDistance = 0.0f; // Zero fits the scene.
    bool bloom = true;
    bool operator==(const SceneRenderSettings&) const = default;
};
