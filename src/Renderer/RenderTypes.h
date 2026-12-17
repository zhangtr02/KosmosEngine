#pragma once

#include "Model.h"
#include <memory>
#include <span>

struct ModelHandle
{
    size_t index;
    Aabb bounds;
    std::shared_ptr<const ModelScene> scene;
};

struct ModelInstance
{
    ModelHandle model;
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

struct RenderView
{
    glm::mat4 view;
    glm::mat4 projection;
    float nearPlane;
    float farPlane;
    Aabb bounds;
};
