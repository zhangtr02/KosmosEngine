#pragma once

#include "Assets/Model/ModelAsset.h"
#include <functional>
#include <utility>

// The main thread owns the catalog. A single loader builds a private batch, then publishes it.
class AssetManager
{
  public:
    using Release = std::function<void(ModelId)>;
    explicit AssetManager(Release release) : release_(std::move(release)) {}
    AssetManager(const AssetManager&) = delete;
    AssetManager& operator=(const AssetManager&) = delete;

    const auto& models() const { return models_; }
    const ModelAsset* find(ModelId id) const;
    const ModelAsset* find(const std::filesystem::path& source) const;
    ModelId allocateId();
    void publish(std::vector<ModelAsset>& batch);
    bool unload(ModelId id);
    size_t unloadUnused();

  private:
    Release release_;
    uint64_t nextId_ = 1;
    std::vector<ModelAsset> models_;
};
