#pragma once

#include "Model.h"
#include <cstdint>
#include <memory>

struct ModelId
{
    size_t index{};
    uint32_t generation{}; // Zero is invalid. Reusing a slot changes its generation.
    bool operator==(const ModelId&) const = default;
};

struct ModelHandle
{
    ModelId id;
    Aabb bounds;
    std::shared_ptr<const ModelScene> scene;
};

struct ModelInstance
{
    ModelHandle model;
    uint32_t objectId; // Stable within a scene. Zero is the picking background.
    glm::mat4 transform{1.0f};
    bool selected = false;
    const ModelPose* pose = nullptr;
    uint32_t materialVariant = defaultMaterialVariant;

    glm::mat4 nodeTransform(uint32_t node) const
    {
        return transform * (pose ? pose->world[node] : model.scene->restWorld[node]);
    }

    bool nodeVisible(uint32_t node) const
    {
        return pose ? pose->visibility[node] != 0 : model.scene->restVisibility[node] != 0;
    }
};
