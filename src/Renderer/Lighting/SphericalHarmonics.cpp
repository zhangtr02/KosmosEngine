#include "SphericalHarmonics.h"

#include "Assets/Textures/TextureSource.h"
#include <algorithm>
#include <cmath>
#include <glm/gtc/quaternion.hpp>
#include <numbers>
#include <vector>

namespace
{
// Real SH ordered by (l, m). The shader only needs the polynomial factors.
constexpr std::array normalization{0.28209479,  -0.48860251, 0.48860251,  -0.48860251, 1.09254843,
                                   -1.09254843, 0.31539157,  -1.09254843, 0.54627422};

std::array<double, 9> polynomial(glm::dvec3 d)
{
    return {1.0,
            d.y,
            d.z,
            d.x,
            d.x * d.y,
            d.y * d.z,
            3.0 * d.z * d.z - 1.0,
            d.z * d.x,
            d.x * d.x - d.y * d.y};
}
} // namespace

IrradianceSH IrradianceSH::project(const float* rgba, uint32_t width, uint32_t height)
{
    // Match environmentDirection in environment.slang. Each lat-long row covers
    // a different solid angle, so polar texels contribute less than equatorial ones.
    constexpr double pi = std::numbers::pi;
    const double dPhi = 2.0 * pi / width;
    const double dTheta = pi / height;
    std::vector<glm::dvec2> longitude(width);
    for (uint32_t x = 0; x < width; ++x)
    {
        const double phi = (x + 0.5) * dPhi - pi;
        longitude[x] = {std::cos(phi), std::sin(phi)};
    }

    std::array<glm::dvec3, 9> sums{};
    for (uint32_t y = 0; y < height; ++y)
    {
        const double theta = (y + 0.5) * dTheta;
        const double radius = std::sin(theta);
        const double up = std::cos(theta);
        const double solidAngle = dPhi * (std::cos(y * dTheta) - std::cos((y + 1) * dTheta));
        for (uint32_t x = 0; x < width; ++x)
        {
            const auto p = polynomial({radius * longitude[x].x, up, radius * longitude[x].y});
            const auto* pixel = rgba + 4 * (size_t(y) * width + x);
            const glm::dvec3 radiance(pixel[0], pixel[1], pixel[2]);
            const auto weighted = radiance * solidAngle;
            for (size_t i = 0; i < sums.size(); ++i)
                sums[i] += weighted * p[i];
        }
    }

    // Projection and reconstruction each contribute one normalization factor.
    // Convolve with max(N.L, 0) / pi once, using its factors for l = 0, 1, 2.
    IrradianceSH result;
    for (size_t i = 0; i < sums.size(); ++i)
    {
        const double diffuse = i == 0 ? 1.0 : i < 4 ? 2.0 / 3.0 : 0.25;
        const double scale = normalization[i] * normalization[i] * diffuse;
        result.coefficients[i] = glm::vec4(glm::vec3(sums[i] * scale), 0.0f);
    }
    return result;
}

IrradianceSH IrradianceSH::fromGltf(const EnvironmentSource& source)
{
    // glTF already stores convolved irradiance. Only fold in reconstruction and 1/pi.
    IrradianceSH result;
    const auto q = glm::conjugate(source.rotation);
    result.worldToLocal = {q.x, q.y, q.z, q.w};
    for (size_t i = 0; i < source.irradiance.size(); ++i)
    {
        const float scale = float(normalization[i] / std::numbers::pi) * source.intensity;
        result.coefficients[i] = glm::vec4(source.irradiance[i] * scale, 0.0f);
    }
    return result;
}

std::optional<SunEstimate> IrradianceSH::estimateSun() const
{
    // As in Filament's IndirectLight, the first-order luminance gradient points
    // toward the dominant light. A uniform or black environment has no direction.
    const auto luminance = [&](size_t i)
    {
        return glm::dot(glm::vec3(coefficients[i]), glm::vec3(0.2126f, 0.7152f, 0.0722f));
    };
    const glm::vec3 gradient(luminance(3), luminance(1), luminance(2));
    const float length = glm::length(gradient);
    if (!std::isfinite(length) || length <= 1e-4f * luminance(0))
        return std::nullopt;

    // Reconstruct irradiance facing the light, then separate chromaticity and intensity.
    const glm::vec3 toLight = gradient / length;
    const auto p = polynomial(toLight);
    glm::vec3 irradiance(0.0f);
    for (size_t i = 0; i < coefficients.size(); ++i)
        irradiance += glm::vec3(coefficients[i]) * float(p[i]);
    irradiance = glm::max(irradiance, 0.0f) * std::numbers::pi_v<float>;
    const float peak = std::max({irradiance.r, irradiance.g, irradiance.b});
    if (!std::isfinite(peak) || peak <= 0.0f)
        return std::nullopt;
    const auto& q = worldToLocal;
    const glm::quat localToWorld(q.w, -q.x, -q.y, -q.z);
    return SunEstimate{localToWorld * -toLight, irradiance / peak, peak};
}
