#pragma once

#include "PhysicsShapeCache.h"

struct CollisionMesh;

PhysicsShapeCache::Entry loadOrCookMesh(const CollisionMesh& mesh, const DerivedDataCache& cache);
