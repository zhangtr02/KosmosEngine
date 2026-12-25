#pragma once

#include "PhysicsShapeCache.h"

struct CollisionMesh;
std::string saveCookedMesh(const CollisionMesh& mesh, const DerivedDataCache& cache,
                           const std::filesystem::path& directory);
PhysicsShapeCache::Entry loadCookedMesh(const std::filesystem::path& file);

PhysicsShapeCache::Entry loadOrCookMesh(const CollisionMesh& mesh, const DerivedDataCache& cache);
