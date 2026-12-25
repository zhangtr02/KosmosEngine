#pragma once

#include "GpuGeometry.h"
#include "GpuMaterials.h"

struct GpuModel
{
    GpuModel() = default;
    GpuModel(const GpuModel&) = delete;
    GpuModel(GpuModel&&) = default;

    GpuGeometry geometry;
    GpuMaterials materials;
    std::vector<MeshPrimitive> primitives;
    VulkanImage environment;
    VulkanBuffer irradiance;
};
