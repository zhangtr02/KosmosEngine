#pragma once

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <functional>
#include <iosfwd>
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

// Publish a complete file using a rename in the destination directory.
void writeFileAtomically(const std::filesystem::path& path,
                         const std::function<void(std::ostream&)>& write);
void writeTextFile(const std::filesystem::path& path, std::string_view text);
