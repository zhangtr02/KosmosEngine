#pragma once

#include <filesystem>

// Built-in resources travel with the executable. Scene references stay relative to the scene.
const std::filesystem::path& executableDirectory();
