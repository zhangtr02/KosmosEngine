#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

// Immutable payloads. The filename identifies both the build format and the contents.
namespace CookedFile
{
std::string write(const std::filesystem::path& directory, uint64_t version, std::string_view data);
std::filesystem::path path(const std::filesystem::path& directory, std::string_view id);
std::string read(const std::filesystem::path& file, uint64_t version, size_t limit);
} // namespace CookedFile
