#include "AssetManager.h"
#include <algorithm>
#include <stdexcept>

namespace fs = std::filesystem;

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

ModelId AssetManager::allocateId()
{
    if (!nextId_)
        throw std::overflow_error("Model IDs exhausted");
    return {nextId_++};
}

void AssetManager::publish(std::vector<ModelAsset>& batch)
{
    models_.reserve(models_.size() + batch.size());
    for (auto& asset : batch)
        models_.push_back(std::move(asset));
    batch.clear();
}

bool AssetManager::unload(ModelId id)
{
    const auto it = std::ranges::find(models_, id, &ModelAsset::id);
    if (it == models_.end() || it->isInUse())
        return false;
    release_(id);
    models_.erase(it);
    return true;
}

size_t AssetManager::unloadUnused()
{
    return std::erase_if(models_,
                         [&](const ModelAsset& asset)
                         {
                             if (asset.isInUse())
                                 return false;
                             release_(asset.id());
                             return true;
                         });
}
