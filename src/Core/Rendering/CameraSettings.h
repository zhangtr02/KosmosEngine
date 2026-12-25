#pragma once

#include <cstdint>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

struct ExposureSettings
{
    bool automatic = true;
    float compensation = 0.0f; // Stops, applied only to automatic exposure.
    float aperture = 16.0f;
    float shutterSeconds = 1.0f / 125.0f;
    float iso = 100.0f;
    bool operator==(const ExposureSettings&) const = default;
};

struct CameraSettings
{
    float verticalFovDegrees = 45.0f;
    float nearPlane = 0.05f;
    float farPlane = 0.0f; // Zero fits the scene bounds.
    ExposureSettings exposure;
    bool operator==(const CameraSettings&) const = default;
};

// Snapshot for one viewport. Projection depends on the render target and scene bounds.
struct CameraView
{
    glm::mat4 view;
    glm::vec3 position;
    CameraSettings settings;
    uint32_t historyId = 0; // Stable across frames. Zero is the editor's free camera.
};
