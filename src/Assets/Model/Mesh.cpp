#include "Mesh.h"

#include <cmath>
#include <glm/geometric.hpp>
#include <utility>

void Vertex::addInfluence(uint16_t joint, float weight)
{
    // Keep the strongest four influences supported by the vertex shader.
    for (int i = 0; i < 4; ++i)
        if (weight > weights[i])
        {
            std::swap(weight, weights[i]);
            std::swap(joint, joints[i]);
        }
}

bool Vertex::normalizeWeights()
{
    const float sum = glm::dot(weights, glm::vec4(1.0f));
    if (!(sum > 0.0f) || !std::isfinite(sum))
        return false;
    weights /= sum;
    return true;
}
