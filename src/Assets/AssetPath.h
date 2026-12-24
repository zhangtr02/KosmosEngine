#pragma once

#include "Core/FileIO.h"

inline std::filesystem::path assetDirectory(const std::filesystem::path& source)
{
    return std::filesystem::canonical(std::filesystem::absolute(source).parent_path());
}

// Only resolve local files under the source directory, including through symlinks.
inline bool isLocalAssetPath(const std::filesystem::path& relative)
{
    const auto text = pathUtf8(relative);
    const auto normalized = relative.lexically_normal();
    return !normalized.empty() && !normalized.has_root_path() && *normalized.begin() != ".." &&
           text.find(':') == std::string::npos && text.find('\0') == std::string::npos;
}

inline std::filesystem::path resolveAssetFile(const std::filesystem::path& directory,
                                              const std::filesystem::path& relative)
{
    namespace fs = std::filesystem;
    if (!isLocalAssetPath(relative))
        return {};
    std::error_code error;
    const auto file = fs::canonical(directory / relative, error);
    if (error)
        return {};
    const auto local = file.lexically_relative(directory);
    if (local.empty() || *local.begin() == ".." || !fs::is_regular_file(file, error))
        return {};
    return file;
}
