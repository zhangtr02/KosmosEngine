#include "AssetManager.h"
#include "AssetPath.h"
#include "ModelImporter.h"
#include "Renderer.h"
#include "Scene/Scene.h"
#include <algorithm>
#include <utility>

namespace fs = std::filesystem;

AssetManager::~AssetManager()
{
    for (const auto* list : {&models_, &pending_})
        for (const auto& asset : *list)
            renderer_.releaseModel(asset.id());
}

const ModelAsset* AssetManager::find(ModelId id) const
{
    const auto it = std::ranges::find(models_, id, &ModelAsset::id);
    return it == models_.end() ? nullptr : &*it;
}

const ModelAsset* AssetManager::find(const fs::path& source) const
{
    const auto path = fs::canonical(source);
    const auto it = std::ranges::find(models_, path, &ModelAsset::source);
    return it == models_.end() ? nullptr : &*it;
}

ModelHandle AssetManager::loadModel(const fs::path& source, const ImportProgress& progress)
{
    if (progress)
        progress(ImportStage::Reading);
    const auto path = fs::canonical(source);
    for (const auto* list : {&models_, &pending_})
    {
        const auto it = std::ranges::find(*list, path, &ModelAsset::source);
        if (it != list->end())
            return it->model;
    }

    const auto stem = pathUtf8(path.stem());
    auto name = stem;
    for (int suffix = 2; std::ranges::find(models_, name, &ModelAsset::name) != models_.end() ||
                         std::ranges::find(pending_, name, &ModelAsset::name) != pending_.end();
         ++suffix)
        name = stem + "-" + std::to_string(suffix);

    auto model = importModel(path, progress);
    ModelAsset asset{path, std::move(name), {}, std::move(model.xmp)};
    // Reserve the entry before uploading so a failed allocation cannot orphan a GPU model.
    if (pending_.size() == pending_.capacity())
        pending_.reserve(pending_.size() * 2 + 1);
    asset.model = renderer_.uploadModel(std::move(model), progress);
    pending_.push_back(std::move(asset));
    return pending_.back().model;
}

void AssetManager::publish()
{
    // Keep completed uploads reusable even if a later model failed or was canceled.
    for (auto& asset : pending_)
        models_.push_back(std::move(asset));
    pending_.clear();
}

bool AssetManager::unload(ModelId id, const Scene& scene)
{
    const auto it = std::ranges::find(models_, id, &ModelAsset::id);
    if (it == models_.end() || scene.uses(id) || !renderer_.releaseModel(id))
        return false;
    models_.erase(it);
    return true;
}

size_t AssetManager::unloadUnused(const Scene& scene)
{
    return std::erase_if(models_,
                         [&](const ModelAsset& asset)
                         {
                             return !scene.uses(asset.id()) && renderer_.releaseModel(asset.id());
                         });
}
