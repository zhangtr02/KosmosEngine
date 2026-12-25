#include "AssetLoader.h"
#include "Assets/AssetPath.h"
#include "Assets/Cache/ModelCache.h"
#include "Assets/CookedFile.h"
#include "Assets/Model/CollisionMesh.h"
#include "Assets/Model/ModelSerializer.h"
#include "Assets/Textures/TextureLoader.h"
#include "Core/JobSystem.h"
#include "Project/AssetManifest.h"
#include "Renderer/Renderer.h"
#include <algorithm>
#include <chrono>
#include <iostream>

namespace fs = std::filesystem;

namespace
{
struct ImportCanceled
{
};

ImportedModel readCookedModel(const fs::path& root, const AssetManifest::Model& asset)
{
    const auto path = CookedFile::path(root / "Models", asset.geometry);
    const auto bytes = CookedFile::read(path, ModelSerializer::version, ModelSerializer::maxBytes);
    auto model = ModelSerializer::decode(bytes, path, ModelSerializer::Format::Cooked);
    if (!asset.physics.empty())
        model.scene.cookedCollision = CookedFile::path(root / "Physics", asset.physics);
    return model;
}
} // namespace

AssetLoader::~AssetLoader()
{
    cancel();
    if (isLoading())
        job_.wait();
    discardPending();
}

void AssetLoader::importModel(const fs::path& source, const Project& project)
{
    start(source, project, false);
}
void AssetLoader::openScene(const fs::path& source, Project project)
{
    start(fs::absolute(source), std::move(project), true);
}

void AssetLoader::start(fs::path source, Project project, bool openingScene)
{
    if (isLoading())
        throw std::logic_error("Asset loader is busy");
    // Hold a snapshot so the worker never traverses the mutable catalog.
    existing_ = assets_.models();
    cancel_ = false;
    stage_ = ImportStage::Reading;
    auto load = [this, openingScene, source = std::move(source), project = std::move(project),
                 defaults = renderer_.sceneDefaults()]() mutable
    {
        Result result;
        const auto report = [this](ImportStage stage)
        {
            if (isCanceling())
                throw ImportCanceled{};
            stage_ = stage;
        };
        try
        {
            report(ImportStage::Reading);
            const auto directory = project.cacheDirectory();
            ModelCache cache(directory);
            TextureLoader textures(directory, jobs_);
            const auto loadSource = [&](const fs::path& file)
            {
                const auto path = fs::canonical(file);
                return loadModel(path, textures, report,
                                 [&]
                                 {
                                     auto model = cache.load(path, report);
                                     model.scene.collisionMesh = buildCollisionMesh(model);
                                     return model;
                                 });
            };
            if (openingScene)
            {
                result.project = std::move(project);
                const auto sceneDirectory = source.parent_path();
                const auto resolve = [&](std::string_view ref)
                {
                    const auto* manifest = result.project.manifest();
                    if (!manifest)
                        return loadSource(result.project.resolve(ref, sceneDirectory));

                    const auto it = manifest->models.find(ref);
                    if (it == manifest->models.end() || !ref.starts_with("res://"))
                        throw std::runtime_error("Unlisted cooked model: " + std::string(ref));
                    // Keep logical identities separate even when two models share a payload.
                    const auto root = result.project.root();
                    const auto local = utf8Path(ref.substr(6));
                    if (!isLocalAssetPath(local))
                        throw std::runtime_error("Invalid cooked model reference");
                    return loadModel(root / local, textures, report,
                                     [&]
                                     {
                                         return readCookedModel(root, it->second);
                                     });
                };
                result.document = SceneSerializer::load(source, resolve, defaults);
            }
            else
                result.modelId = loadSource(source).id;
            result.stats = {cache.stats(), textures.stats()};
            const auto& stats = result.stats.textures;
            if (stats.hits || stats.misses || stats.bypassed)
                std::clog << "Texture DDC " << stats.hits << " hit, " << stats.misses << " miss, "
                          << stats.bypassed << " bypass, " << stats.writeFailures
                          << " write failures\n";
        }
        catch (const ImportCanceled&)
        {
            result.canceled = true;
        }
        return result;
    };
    job_ = jobs_.submit(JobSystem::Priority::Background, std::move(load));
}

std::optional<AssetLoader::Result> AssetLoader::poll()
{
    if (!isLoading() || job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return {};
    existing_.clear();
    // A failed project switch must not publish a partial batch into the current catalog.
    try
    {
        auto result = job_.get();
        if (!isCanceling() && !result.canceled)
        {
            assets_.publish(pending_);
            lastLoad_ = result.stats;
            return result;
        }
    }
    catch (...)
    {
        discardPending();
        throw;
    }
    discardPending();
    Result canceled;
    canceled.canceled = true;
    return canceled;
}

void AssetLoader::discardPending()
{
    for (const auto& asset : pending_)
        renderer_.releaseModel(asset.id());
    pending_.clear();
}

ModelHandle AssetLoader::loadModel(const fs::path& path, TextureLoader& textures,
                                   const ImportProgress& progress,
                                   const std::function<ImportedModel()>& read)
{
    if (progress)
        progress(ImportStage::Reading);
    for (const auto* list : {&existing_, &pending_})
    {
        const auto it = std::ranges::find(*list, path, &ModelAsset::source);
        if (it != list->end())
            return it->handle;
    }

    const auto stem = pathUtf8(path.stem());
    auto name = stem;
    for (int suffix = 2; std::ranges::find(existing_, name, &ModelAsset::name) != existing_.end() ||
                         std::ranges::find(pending_, name, &ModelAsset::name) != pending_.end();
         ++suffix)
        name = stem + "-" + std::to_string(suffix);

    auto model = read();
    ModelAsset asset{path, std::move(name), {}, std::move(model.xmp)};
    // Reserve the entry before uploading so a failed allocation cannot orphan a GPU model.
    if (pending_.size() == pending_.capacity())
        pending_.reserve(pending_.size() * 2 + 1);
    auto scene = std::make_shared<ModelScene>();
    asset.handle = {assets_.allocateId(), model.bounds, scene};
    renderer_.uploadModel(asset.id(), model, textures, progress);
    *scene = std::move(model.scene);
    pending_.push_back(std::move(asset));
    return pending_.back().handle;
}
