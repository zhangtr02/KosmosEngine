#pragma once

#include "Model.h"

Model importGltf(const std::filesystem::path& source, const ImportProgress& progress = {});
