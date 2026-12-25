#pragma once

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
