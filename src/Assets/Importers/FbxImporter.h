#pragma once

#include "Assets/ImportedModel.h"

class AssetDependencies;

ImportedModel importFbx(const std::filesystem::path& source, AssetDependencies& dependencies,
                        const ImportProgress& progress = {});
