#pragma once

#include "Core/Rendering/CameraSettings.h"
#include <optional>

// Document metadata, independent of the scene's main camera.
struct EditorCameraState
{
    struct Pose
    {
        glm::vec3 position;
        float yaw;
        float pitch;
    };
    std::optional<Pose> pose; // Frame the scene when no pose was saved.
    CameraSettings settings;
};
