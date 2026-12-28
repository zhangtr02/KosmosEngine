#include "Project.h"
#include "AssetManifest.h"
#include "Core/FileIO.h"
#include "Core/SystemPaths.h"
#include <algorithm>
#include <fstream>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace fs = std::filesystem;

namespace
{
using Json = nlohmann::ordered_json;
constexpr int version = 1;
constexpr std::string_view prefix = "res://";

fs::path projectFile(const fs::path& path)
{
    if (fileExtension(path) != ".kproject")
        throw std::runtime_error("Expected a .kproject file");
    return fs::weakly_canonical(fs::absolute(path));
}

bool inside(const fs::path& relative)
{
    return !relative.empty() && !relative.has_root_path() && *relative.begin() != "..";
}

std::string portablePath(const fs::path& path)
{
    const auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}
} // namespace

Project Project::create(const fs::path& file)
{
    Project project;
    project.file_ = projectFile(file);
    if (fs::exists(project.file_))
        throw std::runtime_error("Project already exists. Open it instead.");
    project.name_ = pathUtf8(project.file_.stem());
    fs::create_directories(project.assetsDirectory() / "Scenes");
    fs::create_directories(project.assetsDirectory() / "Models");
    fs::create_directories(project.cacheDirectory());
    project.save({});
    return project;
}

Project Project::open(const fs::path& file)
{
    Project project;
    project.file_ = projectFile(file);
    std::ifstream input(project.file_, std::ios::binary);
    if (!input)
        throw std::runtime_error("Cannot open project " + pathUtf8(file));
    const auto data = Json::parse(input);
    if (data.at("version") != version)
        throw std::runtime_error("Unsupported project version");
    project.name_ = data.at("name").get<std::string>();
    if (project.name_.empty() || project.name_.find('\0') != std::string::npos)
        throw std::runtime_error("Invalid project name");
    const auto main = data.value("mainScene", std::string{});
    if (!main.empty())
    {
        project.mainScene_ = project.resolve(main, project.root());
        if (fileExtension(project.mainScene_) != ".kosmos")
            throw std::runtime_error("Expected a .kosmos main scene");
    }
    return project;
}

Project Project::openCooked(const fs::path& file)
{
    Project project;
    project.file_ = fs::canonical(file);
    project.manifest_ = std::make_shared<AssetManifest>(AssetManifest::load(project.file_));
    project.name_ = project.manifest_->name;
    project.mainScene_ = project.resolve(project.manifest_->mainScene, project.root());
    return project;
}

Project Project::forScene(const fs::path& scene)
{
    // Direct scene launches can recover the project from its Assets directory.
    auto dir = fs::weakly_canonical(fs::absolute(scene)).parent_path();
    while (dir.has_relative_path())
    {
        if (dir.filename() == "Assets")
        {
            fs::path found;
            for (const auto& entry : fs::directory_iterator(dir.parent_path()))
                if (fileExtension(entry.path()) == ".kproject" && entry.is_regular_file())
                {
                    if (!found.empty())
                        throw std::runtime_error(
                            "Multiple projects found. Open a .kproject explicitly.");
                    found = entry.path();
                }
            if (!found.empty())
                return open(found);
        }
        dir = dir.parent_path();
    }
    return {};
}

fs::path Project::assetsDirectory() const
{
    return manifest_ ? root() : *this ? root() / "Assets" : fs::path{};
}

fs::path Project::dataDirectory() const
{
    return *this && !manifest_ ? root() / ".kosmos" : userCacheDirectory() / "KosmosEngine";
}

fs::path Project::cacheDirectory() const
{
    if (manifest_)
        return {};
    return dataDirectory() / (*this ? "Cache" : "DerivedDataCache");
}

void Project::save(const fs::path& mainScene) const
{
    const auto main = mainScene.empty() ? std::string{} : reference(mainScene, root());
    const Json data{{"version", version}, {"name", name_}, {"mainScene", main}};
    writeTextFile(file_, data.dump(2) + "\n");
}

std::vector<fs::path> Project::findScenes() const
{
    std::vector<fs::path> scenes;
    if (manifest_)
    {
        for (const auto& ref : manifest_->scenes)
            scenes.push_back(resolve(ref, root()));
        return scenes;
    }
    if (!*this || !fs::is_directory(assetsDirectory()))
        return scenes;

    for (const auto& entry : fs::recursive_directory_iterator(
             assetsDirectory(), fs::directory_options::skip_permission_denied))
    {
        if (fileExtension(entry.path()) == ".kosmos" && entry.is_regular_file() &&
            !entry.is_symlink() && containsAsset(entry.path()))
            scenes.push_back(entry.path());
    }
    std::ranges::sort(scenes,
                      [](const fs::path& a, const fs::path& b)
                      {
                          return a.filename() == b.filename() ? a < b : a.filename() < b.filename();
                      });
    return scenes;
}

void Project::setMainScene(const fs::path& scene)
{
    if (manifest_ || !*this || fileExtension(scene) != ".kosmos" || !fs::is_regular_file(scene))
        throw std::runtime_error("Select a saved scene in an open project");
    auto path = fs::canonical(scene);
    save(path);
    mainScene_ = std::move(path);
}

bool Project::containsAsset(const fs::path& file) const
{
    if (!*this || file.empty())
        return false;
    return inside(fs::weakly_canonical(fs::absolute(file)).lexically_relative(assetsDirectory()));
}

fs::path Project::resolve(std::string_view ref, const fs::path& base) const
{
    if (ref.empty() || ref.find('\0') != std::string_view::npos)
        throw std::runtime_error("Invalid resource path");
    // A cooked launch can select only a scene listed in the manifest.
    if (manifest_ && (!ref.starts_with(prefix) ||
                      std::ranges::find(manifest_->scenes, ref) == manifest_->scenes.end()))
        throw std::runtime_error("Unknown cooked scene: " + std::string(ref));
    if (!ref.starts_with(prefix))
        return (base / utf8Path(ref)).lexically_normal();

    if (!*this)
        throw std::runtime_error("Open a project to resolve " + std::string(ref));
    ref.remove_prefix(prefix.size());
    const auto local = utf8Path(ref);
    if (ref.find(':') != std::string_view::npos || !inside(local.lexically_normal()))
        throw std::runtime_error("Invalid project resource path");
    const auto path = fs::weakly_canonical(assetsDirectory() / local);
    if (!inside(path.lexically_relative(assetsDirectory())))
        throw std::runtime_error("Resource outside project Assets");
    return path;
}

std::string Project::reference(const fs::path& file, const fs::path& base) const
{
    const auto path = fs::weakly_canonical(fs::absolute(file));
    if (!*this)
        return portablePath(path.lexically_proximate(base));
    const auto local = path.lexically_relative(assetsDirectory());
    return inside(local) ? std::string(prefix) + portablePath(local) : portablePath(path);
}
