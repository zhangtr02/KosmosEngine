#pragma once

#include <memory>

struct CollisionMesh;
struct ImportedModel;

std::shared_ptr<const CollisionMesh> buildCollisionMesh(const ImportedModel& model);
