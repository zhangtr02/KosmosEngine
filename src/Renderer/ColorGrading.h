#pragma once

#include <cstdint>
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
    static constexpr uint32_t lutSize = 64;
    static std::vector<uint64_t> makeLut(WhiteBalance balance);
};
