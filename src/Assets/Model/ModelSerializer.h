#pragma once
#include "ImportedModel.h"
#include <string_view>

namespace ModelSerializer
{
// Bump when the field order or a stored native layout changes.
inline constexpr uint32_t version = 2;
inline constexpr size_t maxBytes = 1ull << 30;
enum class Format
{
    Cache,
    Cooked
};
std::string encode(ImportedModel& model, const std::filesystem::path& source,
                   Format format = Format::Cache);
ImportedModel decode(std::string_view bytes, const std::filesystem::path& source,
                     Format format = Format::Cache);
} // namespace ModelSerializer
