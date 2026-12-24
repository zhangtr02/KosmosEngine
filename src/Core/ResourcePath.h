#pragma once

#include <filesystem>

// Built-in resources travel with the executable.
const std::filesystem::path& executableDirectory();

std::filesystem::path userCacheDirectory();
