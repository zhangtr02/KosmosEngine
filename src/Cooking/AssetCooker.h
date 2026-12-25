#pragma once
#include <filesystem>

class JobSystem;
class Project;

// Cook a saved scene, or all scenes when selected is empty. No renderer or window is required.
void cookProject(const Project& project, const std::filesystem::path& output, JobSystem& jobs,
                 const std::filesystem::path& selected = {});
