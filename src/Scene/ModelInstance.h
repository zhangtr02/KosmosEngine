#pragma once

#include "Model.h"
#include <memory>

struct ModelHandle
{
    size_t index;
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
