#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

struct WhiteBalance
{
    float temperature = 0.0f; // [-1, 1] from cool to warm.
    float tint = 0.0f;        // [-1, 1] from green to magenta.
    bool operator==(const WhiteBalance&) const = default;
};

class ColorGrading
{
public:
    // Fixed reference camera (f/16, 1/125 s, ISO 100) keeps HDR lighting in range.
    static constexpr float referenceExposure = 1.0f / (1.2f * 16.0f * 16.0f * 125.0f);

    void resetExposure() { meteredStops_.reset(); }
    void meter(std::span<const uint64_t> linearRgba16f, double now);
    float exposure(float multiplier) const;

    static constexpr uint32_t lutSize = 64;
    static std::vector<uint64_t> makeLut(WhiteBalance balance);

private:
    std::optional<float> meteredStops_;
    double sampleTime_{};
};
