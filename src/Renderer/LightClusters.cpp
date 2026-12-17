#include "LightClusters.h"

#include <algorithm>
#include <cmath>

namespace
{
constexpr uint32_t tileSize = 64;
constexpr uint32_t slices = 16;

// Each screen boundary defines a plane through the camera. A sphere can be skipped only
// when it lies entirely on the wrong side. This also works when it crosses the near plane.
struct TileRange
{
    uint32_t first, end;
};

TileRange tileRange(float position, float depth, float radius, float projection, uint32_t pixels)
{
    const uint32_t count = (pixels + tileSize - 1) / tileSize;
    TileRange range{0, count};
    if (projection < 0.0f)
        position = -position; // Vulkan projection flips Y.
    for (uint32_t i = 0; i <= count; ++i)
    {
        const float pixel = float(std::min(i * tileSize, pixels));
        const float slope = (2.0f * pixel / pixels - 1.0f) / std::abs(projection);
        const float distance = position - slope * depth;
        const float extent = radius * std::sqrt(1.0f + slope * slope);
        if (distance > extent)
            range.first = i;
        if (distance < -extent)
        {
            range.end = i;
            break;
        }
    }
    return range;
}
} // namespace

void LightClusters::build(GpuScene& scene, const RenderView& camera, glm::uvec2 size,
                          std::span<const GpuLight> lights, const RenderSettings& settings)
{
    records_.clear();
    const uint32_t globals = scene.clusterGrid.w;
    scene.clusterGrid = {0, 0, 0, globals};
    scene.clusterDepth = {};
    maxLights_ = static_cast<uint32_t>(lights.size());
    // Unlimited lights affect every cell. Skip the grid entirely if there is nothing to cull.
    if (!settings.clusteredLighting || globals == lights.size())
        return;

    const auto tiles = (size + tileSize - 1u) / tileSize;
    // Fall back to the full light loop if massive overlap would exhaust the index budget.
    constexpr size_t maxRecords = 4 * 1024 * 1024; // 16 MiB of uint32_t entries.
    const size_t cellCount = size_t(tiles.x) * tiles.y * slices;
    size_t recordCount = cellCount + 1;
    if (recordCount > maxRecords)
        return;

    const float near = camera.nearPlane;
    const float scale = slices / std::log2(camera.farPlane / near);
    scene.clusterDepth = {1.0f / near, scale, float(tileSize), 0.0f};
    cells_.resize(cellCount);
    for (auto& cell : cells_)
        cell.clear();

    const auto slice = [&](float depth, float padding)
    {
        const float z = std::log2(depth / near) * scale + padding;
        return uint32_t(std::clamp(z, 0.0f, float(slices - 1)));
    };
    for (uint32_t i = globals; i < lights.size(); ++i)
    {
        const auto& light = lights[i];
        // The range sphere also encloses a spotlight. The shader tests its exact cone.
        const glm::vec3 center(camera.view * glm::vec4(glm::vec3(light.positionRange), 1));
        const float radius = light.positionRange.w;
        const float front = std::max(near, -center.z - radius);
        const float back = std::min(camera.farPlane, -center.z + radius);
        if (front > back)
            continue;

        const auto columns =
            tileRange(center.x, -center.z, radius, camera.projection[0][0], size.x);
        const auto rows = tileRange(center.y, -center.z, radius, camera.projection[1][1], size.y);
        // Pad Z boundaries for rounding in the fragment shader.
        const auto first = slice(front, -1e-4f);
        const auto last = slice(back, 1e-4f);
        recordCount +=
            size_t(columns.end - columns.first) * (rows.end - rows.first) * (last - first + 1);
        if (recordCount > maxRecords)
            return;
        for (uint32_t z = first; z <= last; ++z)
            for (uint32_t y = rows.first; y < rows.end; ++y)
                for (uint32_t x = columns.first; x < columns.end; ++x)
                    cells_[(z * tiles.y + y) * tiles.x + x].push_back(i);
    }

    // One storage buffer: N+1 offsets followed by N lists of light indices.
    // Adjacent offsets delimit a list, including empty cells.
    scene.clusterGrid = {tiles, slices, globals};
    records_.resize(cellCount + 1);
    maxLights_ = globals;
    for (size_t i = 0; i < cells_.size(); ++i)
    {
        const auto& cell = cells_[i];
        maxLights_ = std::max(maxLights_, globals + uint32_t(cell.size()));
        records_[i] = static_cast<uint32_t>(records_.size());
        records_.insert(records_.end(), cell.begin(), cell.end());
    }
    records_[cellCount] = static_cast<uint32_t>(records_.size());
}
