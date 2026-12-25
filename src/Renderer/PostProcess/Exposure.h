#pragma once

#include "Core/Rendering/CameraSettings.h"
#include <optional>

class Exposure
{
  public:
    // The HDR buffer always uses f/16, 1/125 s, ISO 100, independent of the active camera.
    static constexpr float referenceExposure = 1.0f / (1.2f * 16.0f * 16.0f * 125.0f);

    static float ev100(float aperture, float shutterSeconds, float iso);
    static float ev100FromLuminance(float luminance);
    static float exposure(float ev100);

    void reset() { meteredEv100_.reset(); }
    void meter(float meanLog2Luminance, double now);
    float multiplier(const ExposureSettings& settings) const;

  private:
    std::optional<float> meteredEv100_;
    double sampleTime_{};
};
