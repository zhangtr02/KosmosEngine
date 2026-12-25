#pragma once

#include <cstdint>
#include <glm/glm.hpp>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

struct cgltf_extension;
struct cgltf_data;
struct cgltf_texture_view;

struct GltfJsonValue
{
    std::string_view text;
    bool isString;
};

std::optional<GltfJsonValue> gltfJsonProperty(std::string_view json, std::string_view key);
std::vector<GltfJsonValue> gltfJsonArray(std::string_view json);
bool gltfTextureView(std::string_view json, const cgltf_data& data, cgltf_texture_view& view);

namespace gltf
{
const cgltf_extension* findExtension(std::span<const cgltf_extension> extensions,
                                     std::string_view name);
std::optional<uint32_t> pointerIndex(std::string_view token);
float jsonNumber(GltfJsonValue value);

template <glm::length_t N> glm::vec<N, float> jsonVector(GltfJsonValue value)
{
    const auto elements = gltfJsonArray(value.text);
    if (value.isString || elements.size() != N)
        throw std::runtime_error("Invalid glTF extension vector");
    glm::vec<N, float> result;
    for (glm::length_t i = 0; i < N; ++i)
        result[i] = jsonNumber(elements[i]);
    return result;
}
} // namespace gltf
