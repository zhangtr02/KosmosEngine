#pragma once

#include "Assets/ImportProgress.h"
#include "Assets/Model/ImportedModel.h"
#include "DerivedDataCache.h"

// One batch on the import worker. The caller publishes stats on the main thread.
class ModelCache
{
  public:
    struct Stats
    {
        size_t hits{}, misses{};
        double seconds{};
    };

    explicit ModelCache(const std::filesystem::path& directory) : cache_(directory) {}
    ImportedModel load(const std::filesystem::path& source, const ImportProgress& progress = {});
    const Stats& stats() const { return stats_; }

  private:
    DerivedDataCache cache_;
    Stats stats_;
};
