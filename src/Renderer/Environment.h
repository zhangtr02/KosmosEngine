#pragma once

#include "Shadow.h"

struct IrradianceSH;

RenderSettings environmentDefaults(const IrradianceSH& sh, bool loadedPanorama);
ShadowLights prepareLights(GpuScene& scene, std::span<const ModelInstance> instances,
                           const RenderSettings& settings, float exposure);
