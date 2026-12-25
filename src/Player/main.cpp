#include "Core/FileIO.h"
#include "Player.h"
#include "Runtime/Application.h"

#ifdef _WIN32
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
    namespace fs = std::filesystem;
    if (argc != 2 && !(argc == 4 && fs::path(argv[2]) == "--scene"))
    {
        std::cerr << "Usage: KosmosPlayer <scene.kosmos | game.kproject | Manifest.json [--scene "
                     "scene]>\n";
        return EXIT_FAILURE;
    }
    try
    {
        const fs::path file = fs::absolute(argv[1]);
        Project project;
        fs::path scene;
        if (fileExtension(file) == ".kproject" || fileExtension(file) == ".json")
        {
            project =
                fileExtension(file) == ".json" ? Project::openCooked(file) : Project::open(file);
            scene = argc == 4 ? project.resolve(pathUtf8(argv[3]), project.root())
                              : project.mainScene();
            if (scene.empty())
                throw std::runtime_error("No main scene. Set one in the editor or use --scene.");
        }
        else
        {
            if (argc != 2)
                throw std::runtime_error("--scene requires a .kproject file");
            scene = file;
            project = Project::forScene(scene);
        }
        if (fileExtension(scene) != ".kosmos" || !fs::is_regular_file(scene))
            throw std::runtime_error("Expected a .kosmos scene file: " + pathUtf8(scene));
        return Application::run<Player>("Kosmos Player - Loading", scene, std::move(project));
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
