#pragma once

#include "Scene/Entity.h"

enum class PhysicsEventType
{
    CollisionEnter,
    CollisionExit,
    TriggerEnter,
    TriggerExit
};

// Triggers come first. An exit can refer to an entity that has already been removed.
struct PhysicsEvent
{
    PhysicsEventType type;
    Entity first;
    Entity second;
};
