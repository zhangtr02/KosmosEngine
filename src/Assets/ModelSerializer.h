#pragma once
#include "ImportedModel.h"
#include <string_view>

namespace ModelSerializer
{
// Bump when the field order or a stored native layout changes.
inline constexpr uint32_t version = 1;
std::string encode(ImportedModel& model, const std::filesystem::path& source);
ImportedModel decode(std::string_view bytes, const std::filesystem::path& source);
} // namespace ModelSerializer
