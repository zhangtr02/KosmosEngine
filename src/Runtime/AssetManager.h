#pragma once

#include "Scene/SceneInstances.h"
#include <filesystem>
#include <optional>
#include <vector>

class Renderer;
class Scene;

struct ModelAsset
{
    std::filesystem::path source;
    std::string name;
    ModelHandle model;
    std::optional<XmpMetadata> xmp;

    ModelId id() const { return model.id; }
};

class AssetManager
{
  public:
    explicit AssetManager(Renderer& renderer) : renderer_(renderer) {}
    ~AssetManager();
    AssetManager(const AssetManager&) = delete;
    AssetManager& operator=(const AssetManager&) = delete;

    const auto& models() const { return models_; }
    const ModelAsset* find(ModelId id) const;
    const ModelAsset* find(const std::filesystem::path& source) const;

    // One import worker stages assets while the main thread can read the published list.
    ModelHandle loadModel(const std::filesystem::path& source, const ImportProgress& progress = {});
    // Publish and unload only on the main thread, after the import job has finished.
    void publish();
    bool unload(ModelId id, const Scene& scene);
    size_t unloadUnused(const Scene& scene);

  private:
    Renderer& renderer_;
    std::vector<ModelAsset> models_;
    std::vector<ModelAsset> pending_;
};
