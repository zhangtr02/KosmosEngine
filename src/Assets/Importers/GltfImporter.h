#pragma once

#include "Assets/ImportedModel.h"

class AssetDependencies;

ImportedModel importGltf(const std::filesystem::path& source, AssetDependencies& dependencies,
                         const ImportProgress& progress = {});
