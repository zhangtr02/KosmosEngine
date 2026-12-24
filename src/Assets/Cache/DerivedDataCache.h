#pragma once

#include "CacheKey.h"
#include <filesystem>
#include <optional>
#include <string_view>
#include <utility>

// A directory snapshot is cheap to pass to a worker, even across a project switch.
class DerivedDataCache
{
  public:
    DerivedDataCache() = default; // Disabled until a directory is assigned.
    explicit DerivedDataCache(std::filesystem::path directory) : directory_(std::move(directory)) {}

    // Binary bytes. Missing, stale, or corrupt records all behave like a cache miss.
    std::optional<std::string> read(const CacheKey& key, size_t maxBytes) const;
    bool write(const CacheKey& key, std::string_view bytes) const;

  private:
    std::filesystem::path file(const CacheKey& key) const;
    std::filesystem::path directory_;
};
