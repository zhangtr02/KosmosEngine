#pragma once

#include "Assets/ImportedModel.h"

class AssetDependencies;

ImportedModel importModel(const std::filesystem::path& source, AssetDependencies& dependencies,
                          const ImportProgress& progress = {});
