#include "Assets/Cooking/AssetCooker.h"
#include "Core/FileIO.h"
#include "Core/JobSystem.h"
#include "Project/Project.h"
#include <iostream>

#ifdef _WIN32
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
    namespace fs = std::filesystem;
    if ((argc != 4 && argc != 6) || fs::path(argv[2]) != "--output" ||
        (argc == 6 && fs::path(argv[4]) != "--scene"))
    {
        std::cerr << "Usage: KosmosCooker game.kproject --output directory [--scene "
                     "res://Scenes/Main.kosmos]\n";
        return EXIT_FAILURE;
    }
    try
    {
        const auto project = Project::open(argv[1]);
        const auto scene =
            argc == 6 ? project.resolve(pathUtf8(argv[5]), project.root()) : fs::path{};
        JobSystem jobs(JobSystem::Config{.mode = JobSystem::Mode::Throughput});
        cookProject(project, argv[3], jobs, scene);
        return EXIT_SUCCESS;
    }
    catch (const std::exception& e)
    {
        std::cerr << "Cook failed: " << e.what() << '\n';
        return EXIT_FAILURE;
    }
}
