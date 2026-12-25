#pragma once

#include "Assets/ImportProgress.h"
#include "Assets/Model/ImportedModel.h"

class AssetDependencies;

ImportedModel importModel(const std::filesystem::path& source, AssetDependencies& dependencies,
                          const ImportProgress& progress = {});
