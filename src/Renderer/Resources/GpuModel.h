#pragma once

#include "GpuGeometryCache.h"
#include "GpuMaterials.h"

struct GpuModel
{
    GpuModel() = default;
    GpuModel(const GpuModel&) = delete;
    GpuModel(GpuModel&&) = default;

    GeometryHandle geometry;
    GpuMaterials materials;
    std::vector<MeshPrimitive> primitives;
    VulkanImage environment;
    VulkanBuffer irradiance;
};
