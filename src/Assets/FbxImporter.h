#pragma once

#include "Model.h"

Model importFbx(const std::filesystem::path& source, const ImportProgress& progress = {});
