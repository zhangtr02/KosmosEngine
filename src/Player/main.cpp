#include "Assets/AssetPath.h"
#include "Player.h"
#include "Runtime/Application.h"

#ifdef _WIN32
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
    if (argc != 2)
    {
        std::cerr << "Usage: KosmosPlayer <scene.kosmos>\n";
        return EXIT_FAILURE;
    }
    const std::filesystem::path path(argv[1]);
    std::error_code error;
    if (fileExtension(path) != ".kosmos" || !std::filesystem::is_regular_file(path, error))
    {
        std::cerr << "Expected a .kosmos scene file: " << pathUtf8(path) << '\n';
        return EXIT_FAILURE;
    }
    return Application::run<Player>("Kosmos Player - Loading", path);
}
