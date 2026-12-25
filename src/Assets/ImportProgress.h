#pragma once

#include <cstddef>
#include <functional>

enum class ImportStage
{
    Reading,
    BuildingMeshes,
    GeneratingTangents,
    ReadingAnimation,
    UploadingGeometry,
    UploadingTextures,
    Finalizing
};

using ImportProgress = std::function<void(ImportStage)>;

struct ModelCacheStats
{
    size_t hits{}, misses{};
    double seconds{};
};

struct TextureCacheStats
{
    size_t hits{}, misses{}, bypassed{}, writeFailures{};
};
