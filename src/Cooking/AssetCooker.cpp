#include "AssetCooker.h"
#include "Assets/Cache/ModelCache.h"
#include "Assets/CookedFile.h"
#include "Assets/Model/CollisionMesh.h"
#include "Assets/Model/ModelSerializer.h"
#include "Assets/Textures/TextureDecoder.h"
#include "Assets/Textures/TextureLoader.h"
#include "Assets/Textures/TextureSerializer.h"
#include "Core/FileIO.h"
#include "Physics/MeshCooker.h"
#include "Project/AssetManifest.h"
#include "Project/Project.h"
#include "Scene/SceneSerializer.h"
#include <algorithm>
#include <iostream>
#include <random>
#include <stdexcept>

namespace fs = std::filesystem;

namespace
{
constexpr uint32_t maxDimension = 16384;

struct Dependency
{
    fs::path file;
    bool needsMesh = false;
    ModelHandle handle;
};
using Dependencies = std::map<std::string, Dependency, std::less<>>;

std::string reference(const Project& project, const fs::path& file)
{
    if (!project.containsAsset(file) || !fs::is_regular_file(file))
        throw std::runtime_error("Missing asset or outside project Assets: " + pathUtf8(file));
    return project.reference(file, project.root());
}

void stageScenes(const Project& project, const fs::path& selected, const fs::path& output,
                 AssetManifest& manifest, Dependencies& models)
{
    const auto scenes = selected.empty() ? project.findScenes() : std::vector{selected};
    const auto main = selected.empty() ? project.mainScene() : selected;
    if (main.empty())
        throw std::runtime_error("Set a main scene before cooking content.");
    manifest.mainScene = reference(project, main);
    for (const auto& path : scenes)
    {
        const auto ref = reference(project, path);
        if (fileExtension(path) != ".kosmos")
            throw std::runtime_error("Expected a .kosmos scene");
        const auto destination = output / utf8Path(ref.substr(6));
        fs::create_directories(destination.parent_path());
        std::map<std::string, std::string, std::less<>> resolved;
        SceneSerializer::writeRemappedScene(path, destination,
                                            [&](std::string_view name, bool needsMesh)
                                            {
                                                auto [it, inserted] =
                                                    resolved.try_emplace(std::string(name));
                                                if (inserted)
                                                {
                                                    const auto file =
                                                        project.resolve(name, path.parent_path());
                                                    it->second = reference(project, file);
                                                    models[it->second].file = file;
                                                }
                                                models.at(it->second).needsMesh |= needsMesh;
                                                return it->second;
                                            });
        manifest.scenes.push_back(ref);
    }
    if (std::ranges::find(manifest.scenes, manifest.mainScene) == manifest.scenes.end())
        throw std::runtime_error("Main scene is missing from the cooked content");
}

void cookTextures(ImportedModel& model, TextureLoader& textures, const fs::path& output)
{
    // Do not mutate sources while the decoder workers are still reading them.
    std::vector<std::string> ids(model.textures.size());
    textures.load(model.textures, model.materials, true, maxDimension, {},
                  [&](size_t i, const TextureData& data)
                  {
                      if (!data.data)
                          return;
                      if (data.bytes > TextureSerializer::maxPixelBytes)
                          throw std::runtime_error("Cooked texture too large");
                      ids[i] = CookedFile::write(output / "Textures", TextureSerializer::version,
                                                 TextureSerializer::encode(data));
                  });
    for (size_t i = 0; i < ids.size(); ++i)
    {
        auto& t = model.textures[i];
        t.path = ids[i];
        t.embedded = {};
    }
    // Image-based lights store RGBD in the four original channels, not a material BC format.
    if (model.environment)
        for (auto& mip : model.environment->mips)
            for (auto& face : mip)
            {
                const auto data = decodeTexture(face, maxDimension);
                if (data.format != TextureFormat::Rgba8)
                    throw std::runtime_error("Expected RGBA environment face");
                face.path.clear();
                face.encoding = TextureEncoding::Rgba8;
                face.extent = {data.width, data.height};
                face.embedded = {data.data, data.bytes};
            }
}

void build(const Project& project, const fs::path& output, JobSystem& jobs,
           const fs::path& selected)
{
    AssetManifest manifest;
    manifest.name = project.name();
    Dependencies models;
    stageScenes(project, selected, output, manifest, models);
    for (auto folder : {"Models", "Textures", "Physics"})
        fs::create_directories(output / folder);

    const auto directory = project.cacheDirectory();
    ModelCache cache(directory);
    TextureLoader textures(directory, jobs);
    for (auto& [ref, dependency] : models)
    {
        std::clog << "Cooking " << ref << '\n';
        auto model = cache.load(dependency.file);
        auto& entry = manifest.models[ref];
        if (dependency.needsMesh)
        {
            const auto mesh = buildCollisionMesh(model);
            if (!mesh)
                throw std::runtime_error("No collision geometry in " + ref);
            entry.physics = saveCookedMesh(*mesh, DerivedDataCache(directory), output / "Physics");
        }
        cookTextures(model, textures, output);
        const auto data =
            ModelSerializer::encode(model, dependency.file, ModelSerializer::Format::Cooked);
        if (data.size() > ModelSerializer::maxBytes)
            throw std::runtime_error("Cooked model too large: " + ref);
        entry.geometry = CookedFile::write(output / "Models", ModelSerializer::version, data);
        dependency.handle = {ModelId{manifest.models.size()}, model.bounds,
                             std::make_shared<ModelScene>(std::move(model.scene))};
    }

    // Validate hierarchy, material variants and animation clips against the actual models.
    for (const auto& scene : manifest.scenes)
        SceneSerializer::load(output / utf8Path(scene.substr(6)),
                              [&](std::string_view ref)
                              {
                                  return models.at(std::string(ref)).handle;
                              },
                              {});
    manifest.save(output / "Manifest.json");
    std::clog << "Cooked " << manifest.scenes.size() << " scenes, " << models.size() << " models, "
              << textures.stats().hits << " texture hits, " << textures.stats().misses
              << " misses\n";
}
} // namespace

void cookProject(const Project& project, const fs::path& output, JobSystem& jobs,
                 const fs::path& selected)
{
    if (!project || project.manifest() || output.empty())
        throw std::runtime_error("A source project and output directory are required");
    const auto destination = fs::weakly_canonical(fs::absolute(output));
    if (project.containsAsset(destination) ||
        (fs::exists(destination) && (!fs::is_directory(destination) || !fs::is_empty(destination))))
        throw std::runtime_error("Choose an empty output directory outside Assets");
    fs::create_directories(destination.parent_path());
    auto staging =
        destination.parent_path() / (".kosmos-cooking-" + std::to_string(std::random_device{}()));
    if (!fs::create_directory(staging))
        throw std::runtime_error("Cannot create staging directory");
    try
    {
        build(project, staging, jobs, selected);
        if (!fs::exists(destination))
            fs::rename(staging, destination);
        else
        {
            // Keep the selected folder and its permissions. Publish the manifest last.
            if (!fs::is_directory(destination) || !fs::is_empty(destination))
                throw std::runtime_error("Output directory is no longer empty");
            std::vector<fs::path> entries;
            for (const auto& entry : fs::directory_iterator(staging))
                if (entry.path().filename() != "Manifest.json")
                    entries.push_back(entry.path());
            for (const auto& path : entries)
                fs::rename(path, destination / path.filename());
            fs::rename(staging / "Manifest.json", destination / "Manifest.json");
            fs::remove(staging);
        }
    }
    catch (...)
    {
        std::error_code ignored;
        fs::remove_all(staging, ignored);
        throw;
    }
}
