#pragma once

#include "Assets/ImportedModel.h"

ImportedModel importModel(const std::filesystem::path& source, const ImportProgress& progress = {});
