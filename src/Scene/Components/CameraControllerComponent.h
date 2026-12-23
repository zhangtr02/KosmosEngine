#pragma once

// Persistent settings only. Capture and velocity belong to the running session.
struct CameraControllerComponent
{
    float moveSpeed = 5.0f;
    float lookSensitivity = 0.1f;
    float boostMultiplier = 3.0f;
};
