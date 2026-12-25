#pragma once

#include "Assets/Processing/TextureProcessor.h"
#include "DerivedDataCache.h"
#include <array>
#include <mutex>

class JobSystem;

class TextureCache
{
  public:
    enum class Status
    {
        Hit,
        Miss,
        Bypass,
        WriteFailed
    };
    struct Result
    {
        TextureData texture;
        Status status;
    };

    explicit TextureCache(const std::filesystem::path& directory) : cache_(directory) {}
    Result load(const TextureSource& source, const TextureBuildSettings& settings,
                uint32_t maxDimension, JobSystem& jobs) const;

  private:
    DerivedDataCache cache_;
    // A bounded set of locks keeps identical content from being built twice.
    mutable std::array<std::mutex, 64> locks_;
};
