#pragma once

#include "Assets/ImportedModel.h"

ImportedModel importGltf(const std::filesystem::path& source, const ImportProgress& progress = {});
