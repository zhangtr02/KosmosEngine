#pragma once

#include "Assets/Cache/TextureCache.h"
#include "Assets/ImportProgress.h"
#include "Assets/Model/Material.h"
#include "TextureSource.h"
#include <functional>
#include <span>

class JobSystem;

class TextureLoader
{
  public:
    using Consumer = std::function<void(size_t index, const TextureData& texture)>;

    TextureLoader(const std::filesystem::path& directory, JobSystem& jobs)
        : jobs_(jobs), cache_(directory)
    {
    }
    // Optional preparation runs concurrently on decoder threads. Consumption is always
    // on the calling thread in source order, including empty fallback slots.
    void load(std::span<const TextureSource> sources, std::span<const Material> materials,
              bool supportsBC, uint32_t maxDimension, const ImportProgress& progress,
              const Consumer& consume, const Consumer& prepare = {});
    const TextureCacheStats& stats() const { return stats_; }

  private:
    JobSystem& jobs_;
    TextureCache cache_;
    TextureCacheStats stats_;
};
