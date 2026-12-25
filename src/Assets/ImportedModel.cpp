#include "ImportedModel.h"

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

void ImportedModel::prepareGeometryKey()
{
    if (geometryKey != CacheKey::Hash{})
        return;
    // CacheKey preserves field boundaries. Material and node identity are model-local.
    const CacheKey key(
        "GeometryV1", {std::as_bytes(std::span(vertices)), std::as_bytes(std::span(indices)),
                       std::as_bytes(std::span(morphDeltas)), std::as_bytes(std::span(advancedUvs)),
                       std::as_bytes(std::span(instanceTransforms))});
    geometryKey = key.hash;
}

uint32_t ImportedModel::addTexture(TextureSource texture)
{
    const auto found = std::ranges::find(textures, texture);
    const auto index = static_cast<uint32_t>(found - textures.begin());
    if (found == textures.end())
        textures.push_back(std::move(texture));
    return index;
}

glm::vec3 ImportedModel::restPosition(const MeshPrimitive& primitive, const Vertex& vertex) const
{
    const auto offset = scene.nodes[primitive.node].morphOffset;
    glm::vec4 position(vertex.position, 1.0f);
    for (uint32_t target = 0; target < vertex.morph[1]; ++target)
        position +=
            morphDeltas[vertex.morph[0] + target].position * scene.restWeights[offset + target];
    if (primitive.skin == noSkin)
        return glm::vec3(scene.restWorld[primitive.node] * position);
    glm::vec3 result(0.0f);
    for (int i = 0; i < 4; ++i)
        if (vertex.weights[i] > 0.0f)
            result += vertex.weights[i] *
                      glm::vec3(scene.restJoints[primitive.skin + vertex.joints[i]] * position);
    return result;
}

void ImportedModel::includeJointBounds(const MeshPrimitive& primitive, const Vertex& vertex)
{
    for (int i = 0; i < 4; ++i)
    {
        if (vertex.weights[i] <= 0.0f)
            continue;
        auto& joint = scene.joints[primitive.skin + vertex.joints[i]];
        if (primitive.morphCount)
            joint.morphNode = primitive.node;
        if (!joint.meshBounds)
            joint.meshBounds.emplace();
        joint.meshBounds->expand(vertex.position);
    }
}
