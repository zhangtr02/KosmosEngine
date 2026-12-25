#pragma once
#include "gpu_draw.slang"

[[vk::binding(13, 0)]] StructuredBuffer<float4> geometryData;
#ifndef DIRECT_ONLY
[[vk::binding(5, 1)]] StructuredBuffer<GpuDraw> draws;
#endif

float4x4 instancedTransform(float4x4 model, uint instance)
{
#ifndef DIRECT_ONLY
    // Only indirect draws use firstInstance as a draw index. glTF instances use geometryData.
    if ((constants.flags & IndirectFlag) != 0)
        return draws[instance].model;
#endif
    if (instance == 0)
        return model;
    const uint first = (instance - 1) * 4;
    const float4x4 columns = float4x4(geometryData[first], geometryData[first + 1],
                                    geometryData[first + 2], geometryData[first + 3]);
    return mul(model, transpose(columns));
}
