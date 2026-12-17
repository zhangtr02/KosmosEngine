#include "Model.h"

#include <cmath>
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

uint32_t Model::addTexture(TextureSource texture)
{
    const auto found = std::ranges::find(textures, texture);
    const auto index = static_cast<uint32_t>(found - textures.begin());
    if (found == textures.end())
        textures.push_back(std::move(texture));
    return index;
}

glm::vec3 Model::restPosition(const Draw& draw, const Vertex& vertex) const
{
    const auto offset = scene.nodes[draw.node].morphOffset;
    glm::vec4 position(vertex.position, 1.0f);
    for (uint32_t target = 0; target < vertex.morph[1]; ++target)
        position +=
            morphDeltas[vertex.morph[0] + target].position * scene.restWeights[offset + target];
    if (draw.skin == noSkin)
        return glm::vec3(scene.restWorld[draw.node] * position);
    glm::vec3 result(0.0f);
    for (int i = 0; i < 4; ++i)
        if (vertex.weights[i] > 0.0f)
            result += vertex.weights[i] *
                      glm::vec3(scene.restJoints[draw.skin + vertex.joints[i]] * position);
    return result;
}

void Model::includeJointBounds(const Draw& draw, const Vertex& vertex)
{
    for (int i = 0; i < 4; ++i)
    {
        if (vertex.weights[i] <= 0.0f)
            continue;
        auto& joint = scene.joints[draw.skin + vertex.joints[i]];
        if (draw.morphCount)
            joint.morphNode = draw.node;
        auto& jointBounds = joint.meshBounds;
        if (!jointBounds)
            jointBounds = ModelBounds{vertex.position, vertex.position};
        else
        {
            jointBounds->minimum = glm::min(jointBounds->minimum, vertex.position);
            jointBounds->maximum = glm::max(jointBounds->maximum, vertex.position);
        }
    }
}
