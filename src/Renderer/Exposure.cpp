#include "Exposure.h"

#include <algorithm>
#include <cmath>

float Exposure::ev100(float aperture, float shutterSeconds, float iso)
{
    // Filament's physical camera limits.
    aperture = std::clamp(aperture, 0.5f, 64.0f);
    shutterSeconds = std::clamp(shutterSeconds, 1.0f / 25000.0f, 60.0f);
    iso = std::clamp(iso, 10.0f, 204800.0f);
    return std::log2(aperture * aperture / shutterSeconds * (100.0f / iso));
}

float Exposure::ev100FromLuminance(float luminance)
{
    // Reflected-light meter calibration constant K = 12.5.
    return std::log2(luminance * (100.0f / 12.5f));
}

float Exposure::exposure(float ev100)
{
    return 1.0f / (1.2f * std::exp2(ev100));
}

void Exposure::meter(float meanLog2Luminance, double now)
{
    if (!std::isfinite(meanLog2Luminance))
        return;

    // Recover the geometric mean before the fixed HDR exposure was applied.
    const float luminance = std::exp2(meanLog2Luminance) / referenceExposure;
    const float referenceEv100 = -std::log2(1.2f * referenceExposure);
    const float target = std::clamp(ev100FromLuminance(luminance), referenceEv100 - 16.0f,
                                    referenceEv100 + 16.0f);

    // Adapt in stops, starting at the first valid measurement.
    const float delta = static_cast<float>(std::clamp(now - sampleTime_, 0.0, 0.25));
    sampleTime_ = now;
    const float weight = 1.0f - std::exp(-4.0f * delta);
    meteredEv100_ = std::lerp(meteredEv100_.value_or(target), target, weight);
}

float Exposure::multiplier(const ExposureSettings& settings) const
{
    float cameraEv;
    if (settings.automatic)
    {
        if (!meteredEv100_)
            return 1.0f;
        cameraEv = *meteredEv100_ - settings.compensation;
    }
    else
        cameraEv = ev100(settings.aperture, settings.shutterSeconds, settings.iso);

    // Lighting already includes referenceExposure. Apply only the ratio in postprocessing.
    return exposure(cameraEv) / referenceExposure;
}
