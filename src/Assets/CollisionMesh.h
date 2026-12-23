#pragma once

#include <cstdint>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <vector>

// Compact rest geometry. Instanced primitives share their index range until cooking.
struct CollisionMesh
{
    struct Part
    {
        uint32_t firstIndex;
        uint32_t indexCount;
        glm::mat4 transform;
    };
    std::vector<glm::vec3> positions;
    std::vector<uint32_t> indices;
    std::vector<Part> parts;
};
