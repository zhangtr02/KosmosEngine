#include "Core/FileIO.h"
#include "Player.h"
#include "Runtime/Application.h"
#include <charconv>
#include <span>
#include <stdexcept>

namespace fs = std::filesystem;

namespace
{
constexpr auto usage =
    "Usage: KosmosPlayer <game.kproject | Manifest.json | scene.kosmos> [--scene path]\n"
    "  --benchmark [--warmup 150] [--frames 600] [--aa off|2x|4x|taa]\n"
    "  Runs the scene at a fixed simulation step, with VSync off when supported.\n";

struct Options
{
    std::optional<std::string> scene;
    std::optional<BenchmarkSettings> benchmark;
};

Options parseOptions(std::span<const std::string> args)
{
    Options options;
    if (std::ranges::find(args, "--benchmark") != args.end())
        options.benchmark.emplace();

    while (!args.empty())
    {
        const auto& key = args.front();
        args = args.subspan(1);
        if (key == "--benchmark")
            continue;
        if (key != "--scene" && key != "--frames" && key != "--warmup" && key != "--aa")
            throw std::runtime_error("Unknown option: " + key);
        if (args.empty() || args.front().empty() || args.front().starts_with("--"))
            throw std::runtime_error("Missing value for " + key);
        const auto& value = args.front();
        args = args.subspan(1);
        if (key == "--scene")
        {
            options.scene = value;
            continue;
        }

        if (!options.benchmark)
            throw std::runtime_error(key + " requires --benchmark");
        if (key == "--aa")
        {
            auto& mode = options.benchmark->antiAliasing;
            if (value == "off")
                mode = AntiAliasing::Off;
            else if (value == "2x")
                mode = AntiAliasing::Msaa2x;
            else if (value == "4x")
                mode = AntiAliasing::Msaa4x;
            else if (value == "taa")
                mode = AntiAliasing::Taa;
            else
                throw std::runtime_error("Unknown anti-aliasing mode: " + value);
            continue;
        }
        auto& count = key == "--frames" ? options.benchmark->frames : options.benchmark->warmup;
        const auto end = value.data() + value.size();
        const auto [ptr, ec] = std::from_chars(value.data(), end, count);
        if (ec != std::errc{} || ptr != end || count > 1000000 || (key == "--frames" && !count))
            throw std::runtime_error("Invalid frame count for " + key + ": " + value);
    }
    return options;
}
} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
    try
    {
        if (argc < 2 || fs::path(argv[1]) == "--help")
        {
            std::cout << usage;
            return argc < 2 ? EXIT_FAILURE : EXIT_SUCCESS;
        }
        std::vector<std::string> args;
        for (int i = 2; i < argc; ++i)
            args.push_back(pathUtf8(argv[i]));
        auto options = parseOptions(args);
        const fs::path file = fs::absolute(argv[1]);
        Project project;
        fs::path scene;
        if (fileExtension(file) == ".kproject" || fileExtension(file) == ".json")
        {
            project =
                fileExtension(file) == ".json" ? Project::openCooked(file) : Project::open(file);
            scene = options.scene ? project.resolve(*options.scene, project.root())
                                  : project.mainScene();
            if (scene.empty())
                throw std::runtime_error("No main scene. Set one in the editor or use --scene.");
        }
        else
        {
            if (options.scene)
                throw std::runtime_error("--scene requires a .kproject file or Manifest.json");
            scene = file;
            project = Project::forScene(scene);
        }
        if (fileExtension(scene) != ".kosmos" || !fs::is_regular_file(scene))
            throw std::runtime_error("Expected a .kosmos scene file: " + pathUtf8(scene));
        Application::Settings app{.window = {"Kosmos Player - Loading"}};
        if (options.benchmark)
            app.renderer.vsync = false;
        return Application::run<Player>(app, scene, std::move(project), options.benchmark);
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
