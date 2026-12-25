#pragma once

#include "Assets/Model/ModelScene.h"

struct ModelPose
{
    std::vector<NodeTransform> local;
    std::vector<glm::mat4> world;
    std::vector<uint8_t> visibility;
    std::vector<glm::mat4> joints;
    std::vector<float> morphWeights;
    std::vector<MaterialValues> materials;
    Aabb bounds{};
    uint64_t revision = 0; // Changes on evaluation, stays constant while paused.
};
