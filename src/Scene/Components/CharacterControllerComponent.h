#pragma once

// Authored settings. Velocity and contacts only live in a play session.
struct CharacterControllerComponent
{
    float moveSpeed = 5.0f;
    float jumpHeight = 1.2f;
    float maxSlopeDegrees = 45.0f;

    bool operator==(const CharacterControllerComponent&) const = default;
};
