#pragma once

#include "Animation/ModelPose.h"
#include "Assets/Model/ModelHandle.h"

// Poses are borrowed only for synchronous frame submission.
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

struct LightInstance
{
    // Both imported nodes and independent lights arrive with their world transform resolved.
    PunctualLight light;
    glm::mat4 world;
};

struct RenderScene
{
    std::vector<ModelInstance> models;
    std::vector<LightInstance> lights;
};
