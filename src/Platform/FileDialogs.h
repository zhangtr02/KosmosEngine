#pragma once

#include <filesystem>

class Window;

struct FileDialog
{
    const char* title;
    const char* description;
    const char* pattern;
    const char* extension = nullptr;
    std::filesystem::path directory;
    bool save = false;
    bool confirmOverwrite = true;
};

namespace FileDialogs
{
std::filesystem::path chooseFile(const Window& window, const FileDialog& options);
std::filesystem::path chooseDirectory(const Window& window, const char* title);
} // namespace FileDialogs
