#include "AssetLoader.h"
#include "Assets/AssetPath.h"
#include "Assets/Importers/ModelImporter.h"
#include "Assets/Processing/CollisionMeshBuilder.h"
#include "Renderer/Renderer.h"
#include <algorithm>
#include <chrono>

namespace fs = std::filesystem;

namespace
{
struct ImportCanceled
{
};
} // namespace

AssetLoader::~AssetLoader()
{
    cancel();
    if (isLoading())
        job_.wait();
}

void AssetLoader::importModel(const fs::path& source) { start(source, std::nullopt); }
void AssetLoader::openScene(const fs::path& source, Project project)
{
    start(fs::absolute(source), std::move(project));
}

void AssetLoader::start(fs::path source, std::optional<Project> project)
{
    if (isLoading())
        throw std::logic_error("Asset loader is busy");
    // Hold a snapshot so the worker never traverses the mutable catalog.
    existing_ = assets_.models();
    cancel_ = false;
    stage_ = ImportStage::Reading;
    auto load = [this, source = std::move(source), project = std::move(project),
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
            if (project)
            {
                result.project = std::move(*project);
                const auto directory = source.parent_path();
                const auto resolve = [&](std::string_view ref)
                {
                    return loadModel(result.project.resolve(ref, directory), report);
                };
                result.document = SceneSerializer::load(source, resolve, defaults);
            }
            else
                result.modelId = loadModel(source, report).id;
        }
        catch (const ImportCanceled&)
        {
            result.canceled = true;
        }
        return result;
    };
    job_ = std::async(std::launch::async, std::move(load));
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

ModelHandle AssetLoader::loadModel(const fs::path& source, const ImportProgress& progress)
{
    if (progress)
        progress(ImportStage::Reading);
    const auto path = fs::canonical(source);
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

    auto model = ::importModel(path, progress);
    ModelAsset asset{path, std::move(name), {}, std::move(model.xmp)};
    // Reserve the entry before uploading so a failed allocation cannot orphan a GPU model.
    if (pending_.size() == pending_.capacity())
        pending_.reserve(pending_.size() * 2 + 1);
    auto scene = std::make_shared<ModelScene>();
    asset.handle = {assets_.allocateId(), model.bounds, scene};
    model.scene.collisionMesh = buildCollisionMesh(model);
    renderer_.uploadModel(asset.id(), model, progress);
    *scene = std::move(model.scene);
    pending_.push_back(std::move(asset));
    return pending_.back().handle;
}
