#pragma once

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>

// Private to the Jolt backend. Mesh cooking can precede the first PhysicsWorld.
void initializeJolt();

struct PhysicsMesh
{
    JPH::ShapeRefC shape;
};
