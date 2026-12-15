#include "ColorGrading.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <glm/gtc/packing.hpp>
#include <glm/mat3x3.hpp>
#include <glm/matrix.hpp>

namespace
{
constexpr float middleGray = 0.18f;
constexpr glm::vec3 ap1Luminance(0.27222872f, 0.67408177f, 0.05368952f);

// Filament's temperature and tint controls move the assumed illuminant along
// and across the daylight locus. Adapt that white back to D65 in CAT16 LMS.
glm::mat3 whiteBalanceMatrix(WhiteBalance balance)
{
    if (balance == WhiteBalance{})
        return glm::mat3(1.0f);

    const float temperature = std::clamp(balance.temperature, -1.0f, 1.0f);
    const float tint = std::clamp(balance.tint, -1.0f, 1.0f);
    const float x = 0.31271f - temperature * (temperature < 0.0f ? 0.0214f : 0.066f);
    const float y = 2.87f * x - 3.0f * x * x - 0.275f + 0.066f * tint;
    const glm::vec3 whiteXYZ = glm::vec3(x, y, 1.0f - x - y) / y;

    // Column-major matrices. Kosmos feeds linear sRGB into ACES.
    constexpr glm::mat3 srgbToXYZ(
        0.412456f, 0.212673f, 0.0193339f,
        0.357576f, 0.715152f, 0.1191920f,
        0.180438f, 0.072175f, 0.9503040f);
    constexpr glm::mat3 xyzToLms(
         0.401288f, -0.250268f, -0.002079f,
         0.650173f,  1.204414f,  0.048952f,
        -0.051461f,  0.045854f,  0.953127f);
    constexpr glm::vec3 d65Lms(0.975533f, 1.016483f, 1.084837f);
    const glm::vec3 gain = d65Lms / (xyzToLms * whiteXYZ);
    const glm::mat3 srgbToLms = xyzToLms * srgbToXYZ;
    const glm::mat3 scale(gain.x, 0, 0, 0, gain.y, 0, 0, 0, gain.z);
    return glm::inverse(srgbToLms) * scale * srgbToLms;
}

// ACES 1.3, RRT + sRGB (100 nits, dim surround) ODT.
// https://github.com/ampas/aces-dev/tree/v1.3/transforms/ctl
// GLM stores columns. The outer matrices include Bradford adaptation between D65 and D60.
constexpr glm::mat3 srgbToAP0(
    0.43963298f, 0.08977644f, 0.01754117f,
    0.38298870f, 0.81343943f, 0.11154655f,
    0.17737832f, 0.09678413f, 0.87091228f);
constexpr glm::mat3 ap0ToAP1(
     1.4514393f, -0.0765538f,  0.0083161f,
    -0.2365107f,  1.1762297f, -0.0060324f,
    -0.2149286f, -0.0996759f,  0.9977163f);
constexpr glm::mat3 ap1ToSrgb(
     1.70505099f, -0.13025642f, -0.02400336f,
    -0.62179212f,  1.14080474f, -0.12896898f,
    -0.08325887f, -0.01054832f,  1.15297233f);

// Normalized cubic basis centered on red, with a total width of 135 degrees.
float redWeight(glm::vec3 c)
{
    const float hue = std::atan2(std::sqrt(3.0f) * (c.g - c.b), 2.0f * c.r - c.g - c.b);
    const float x = std::abs(glm::degrees(hue)) / 33.75f;
    if (x < 1.0f)
        return 1.0f - x * x * (1.5f - 0.75f * x);
    const float tail = std::max(2.0f - x, 0.0f);
    return 0.25f * tail * tail * tail;
}

glm::vec3 applyGlowAndRedModifier(glm::vec3 c)
{
    const float hi = std::max({c.r, c.g, c.b});
    const float lo = std::min({c.r, c.g, c.b});
    const float saturation = (hi - lo) / std::max(hi, 0.01f);
    if (saturation == 0.0f)
        return c;

    // Glow brightens dark, saturated colors. YC measures brightness including chroma.
    const float chroma =
        std::sqrt(std::max(0.0f, c.b * (c.b - c.g) + c.g * (c.g - c.r) + c.r * (c.r - c.b)));
    const float yc = (c.r + c.g + c.b + 1.75f * chroma) / 3.0f;
    const float x = (saturation - 0.4f) / 0.2f;
    const float t = std::max(1.0f - std::abs(x) * 0.5f, 0.0f);
    const float sigmoid = 0.5f * (1.0f + std::copysign(1.0f - t * t, x));
    c *= 1.0f + 0.05f * sigmoid * std::clamp(0.08f / yc - 0.5f, 0.0f, 1.0f);
    c.r += redWeight(c) * saturation * (0.03f - c.r) * 0.18f;
    return c;
}

// Quadratic B-spline on one side of middle gray. N control points span N - 2 intervals.
template<size_t N>
float spline(float position, const float (&points)[N])
{
    const float x = std::clamp(position, 0.0f, 1.0f) * (N - 2);
    const size_t i = std::min(static_cast<size_t>(x), N - 3);
    const float t = x - float(i);
    return 0.5f * (1.0f - t) * (1.0f - t) * points[i] +
           (0.5f + t - t * t) * points[i + 1] + 0.5f * t * t * points[i + 2];
}

// ACESlib.Tonescales c5. Keep log10 luminance as the input to the next spline.
float rrtLogLuminance(float stops)
{
    constexpr float low[]{-4.0f, -4.0f, -3.15737658f, -0.48525000f, 1.84773247f};
    constexpr float high[]{-0.71854824f, 2.08103072f, 3.66812412f, 4.0f, 4.0f};
    return stops < 0.0f ? spline((stops + 15.0f) / 15.0f, low) : spline(stops / 18.0f, high);
}

float toneScale(float channel)
{
    // The sRGB ODT uses the c9 cinema curve, then scales black and white to [0, 1].
    constexpr float low[]{-1.69897000f, -1.69897000f, -1.4779f, -1.2291f, -0.8648f,
                          -0.4480f, 0.00518f, 0.45110803f, 0.91137444f};
    constexpr float high[]{0.51543870f, 0.84704378f, 1.1358f, 1.3802f, 1.5197f,
                           1.5985f, 1.6467f, 1.67460914f, 1.68787334f};
    static const float black = rrtLogLuminance(-6.5f);
    static const float mid = rrtLogLuminance(0.0f);
    static const float white = rrtLogLuminance(6.5f);
    const float y = rrtLogLuminance(std::log2(std::max(channel, 1e-6f) / middleGray));
    if (y <= black)
        return 0.0f;
    float logOutput;
    if (y < mid)
        logOutput = spline((y - black) / (mid - black), low);
    else if (y < white)
        logOutput = spline((y - mid) / (white - mid), high);
    else
        logOutput = std::log10(48.0f) + 0.04f * (y - white);
    return (std::pow(10.0f, logOutput) - 0.02f) / (48.0f - 0.02f);
}

glm::vec3 aces(glm::vec3 linearSrgb)
{
    const glm::vec3 ap0 = applyGlowAndRedModifier(srgbToAP0 * linearSrgb);
    glm::vec3 ap1 = glm::max(ap0ToAP1 * ap0, 0.0f);
    ap1 = glm::mix(glm::vec3(glm::dot(ap1, ap1Luminance)), ap1, 0.96f);
    ap1 = {toneScale(ap1.r), toneScale(ap1.g), toneScale(ap1.b)};

    // Dim surround changes luminance while preserving chromaticity.
    const float y = glm::dot(ap1, ap1Luminance);
    if (y <= 0.0f)
        return glm::vec3(0.0f);
    ap1 *= std::pow(y, 0.9811f - 1.0f);
    ap1 = glm::mix(glm::vec3(glm::dot(ap1, ap1Luminance)), ap1, 0.93f);
    return glm::clamp(ap1ToSrgb * ap1, 0.0f, 1.0f);
}
} // namespace

std::vector<uint64_t> ColorGrading::makeLut(WhiteBalance balance)
{
    const glm::mat3 adapt = whiteBalanceMatrix(balance);
    // Inverse of applyColorGrading in postprocess.slang. Concentrate samples near black.
    std::array<float, lutSize> axis;
    for (uint32_t i = 0; i < lutSize; ++i)
        axis[i] = (std::exp2(11.0f * float(i) / float(lutSize - 1)) - 1.0f) / 32.0f;

    std::vector<uint64_t> pixels;
    pixels.reserve(lutSize * lutSize * lutSize);
    for (float b : axis)
        for (float g : axis)
            for (float r : axis)
            {
                const auto balanced = glm::max(adapt * glm::vec3(r, g, b), 0.0f);
                pixels.push_back(glm::packHalf4x16(glm::vec4(aces(balanced), 1.0f)));
            }
    return pixels;
}

void ColorGrading::meter(std::span<const uint64_t> linearRgba16f, double now)
{
    constexpr glm::vec3 luminanceWeights(0.2126f, 0.7152f, 0.0722f);
    float logLuminanceSum = 0.0f;
    uint32_t count = 0;
    for (uint64_t packed : linearRgba16f)
    {
        const glm::vec3 rgb(glm::unpackHalf4x16(packed));
        const float luminance = glm::dot(rgb, luminanceWeights);
        // Ignore the cleared background.
        if (luminance <= 0.0f || !std::isfinite(luminance))
            continue;
        logLuminanceSum += std::log2(luminance);
        ++count;
    }
    if (count == 0)
        return;

    const float target = std::clamp(std::log2(middleGray) - logLuminanceSum / float(count),
                                    -16.0f, 16.0f);
    const float delta = static_cast<float>(std::clamp(now - sampleTime_, 0.0, 0.25));
    sampleTime_ = now;
    const float weight = 1.0f - std::exp(-4.0f * delta);
    meteredStops_ = glm::mix(meteredStops_.value_or(target), target, weight);
}

float ColorGrading::exposure(float multiplier) const
{
    return multiplier * std::exp2(meteredStops_.value_or(0.0f));
}
