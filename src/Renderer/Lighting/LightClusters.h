#pragma once

#include "Renderer/Scene/RenderView.h"
#include "Renderer/ShaderTypes.h"
#include <span>
#include <vector>

// CPU-built lists for the forward pass. Keep the cell storage across frames.
class LightClusters
{
  public:
    void build(GpuScene& scene, const RenderView& camera, glm::uvec2 size,
               std::span<const GpuLight> lights);

    std::span<const uint32_t> records() const { return records_; }
    uint32_t maxLights() const { return maxLights_; }

  private:
    std::vector<std::vector<uint32_t>> cells_;
    std::vector<uint32_t> records_;
    uint32_t maxLights_{};
};
