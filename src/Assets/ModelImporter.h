#pragma once

#include "Model.h"

Model importModel(const std::filesystem::path& source, const ImportProgress& progress = {});
