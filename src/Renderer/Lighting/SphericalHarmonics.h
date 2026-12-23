#pragma once

#include <array>
#include <cstdint>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <optional>

struct EnvironmentSource;

struct SunEstimate
{
    glm::vec3 direction; // Direction in which light travels.
    glm::vec3 color;
    float intensity; // Relative to the environment intensity.
};

// Three bands of diffuse lighting (E / pi). Layout matches IrradianceSH in lighting.slang.
struct IrradianceSH
{
    std::array<glm::vec4, 9> coefficients{};
    glm::vec4 worldToLocal{0, 0, 0, 1}; // Quaternion, xyzw.

    static IrradianceSH project(const float* rgba, uint32_t width, uint32_t height);
    static IrradianceSH fromGltf(const EnvironmentSource& source);
    std::optional<SunEstimate> estimateSun() const;
};
static_assert(sizeof(IrradianceSH) == 160);
