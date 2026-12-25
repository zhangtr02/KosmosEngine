#pragma once

#include <filesystem>

struct GLFWwindow;
enum class FileAction;
class Project;

namespace FileDialogs
{
std::filesystem::path chooseFile(GLFWwindow* window, FileAction action,
                                 const Project& currentProject);
std::filesystem::path chooseCookDirectory(GLFWwindow* window);
} // namespace FileDialogs
