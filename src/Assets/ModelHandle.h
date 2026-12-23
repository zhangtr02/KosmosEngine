#pragma once

#include "ModelScene.h"
#include <compare>
#include <memory>

// Logical IDs are never recycled during the lifetime of an asset manager.
struct ModelId
{
    uint64_t value{};
    auto operator<=>(const ModelId&) const = default;
};

struct ModelHandle
{
    ModelId id;
    Aabb bounds;
    std::shared_ptr<const ModelScene> scene;
};
