#pragma once

#include "Math/Aabb.h"
#include "Math/Ray.h"

class Scene;
namespace SceneQuery
{
Aabb bounds(const Scene& scene);
// Returns infinity on a miss.
float raycastBounds(const Scene& scene, const Ray& ray, float nearPlane);
} // namespace SceneQuery
