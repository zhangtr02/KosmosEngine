#pragma once

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <string_view>

inline std::string pathUtf8(const std::filesystem::path& path)
{
    const auto utf8 = path.u8string();
    return {utf8.begin(), utf8.end()};
}

inline std::filesystem::path utf8Path(std::string_view text)
{
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

inline std::string fileExtension(const std::filesystem::path& path)
{
    auto extension = pathUtf8(path.extension());
    std::ranges::transform(extension, extension.begin(),
                           [](unsigned char c)
                           {
                               return static_cast<char>(std::tolower(c));
                           });
    return extension;
}

inline std::filesystem::path assetDirectory(const std::filesystem::path& source)
{
    return std::filesystem::canonical(std::filesystem::absolute(source).parent_path());
}

// Only resolve local files under the source directory, including through symlinks.
inline std::filesystem::path resolveAssetFile(const std::filesystem::path& directory,
                                              const std::filesystem::path& relative)
{
    namespace fs = std::filesystem;
    const auto text = pathUtf8(relative);
    const auto normalized = relative.lexically_normal();
    if (normalized.empty() || normalized.has_root_path() || *normalized.begin() == ".." ||
        text.find(':') != std::string::npos || text.find('\0') != std::string::npos)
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
