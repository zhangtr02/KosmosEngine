#pragma once

#include "Assets/ImportedModel.h"

ImportedModel importFbx(const std::filesystem::path& source, const ImportProgress& progress = {});
