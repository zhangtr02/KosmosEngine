#pragma once

#include "Assets/AssetManager.h"
#include "Assets/Cache/ModelCache.h"
#include "Assets/ImportProgress.h"
#include "Assets/Textures/TextureLoader.h"
#include "Project/Project.h"
#include "Scene/SceneSerializer.h"
#include <atomic>
#include <functional>
#include <future>

class JobSystem;
class Renderer;

class AssetLoader
{
  public:
    struct Stats
    {
        ModelCache::Stats models;
        TextureLoader::Stats textures;
    };

    struct Result
    {
        std::optional<SceneDocument> document;
        Project project;
        ModelId modelId;
        Stats stats;
        bool canceled = false;
    };

    AssetLoader(AssetManager& assets, Renderer& renderer, JobSystem& jobs)
        : assets_(assets), renderer_(renderer), jobs_(jobs)
    {
    }
    ~AssetLoader();
    void importModel(const std::filesystem::path& source, const Project& project);
    const Stats& lastLoad() const { return lastLoad_; }
    void openScene(const std::filesystem::path& source, Project project);
    bool isLoading() const { return job_.valid(); }
    ImportStage stage() const { return stage_.load(); }
    bool isCanceling() const { return cancel_.load(); }
    void cancel() { cancel_ = true; }
    std::optional<Result> poll();

  private:
    void start(std::filesystem::path source, Project project, bool openingScene);
    void discardPending();
    ModelHandle loadModel(const std::filesystem::path& path, TextureLoader& textures,
                          const ImportProgress& progress,
                          const std::function<ImportedModel()>& read);

    Stats lastLoad_;
    AssetManager& assets_;
    Renderer& renderer_;
    JobSystem& jobs_;
    std::atomic<ImportStage> stage_{ImportStage::Reading};
    std::atomic<bool> cancel_{false};
    std::future<Result> job_;
    std::vector<ModelAsset> existing_, pending_;
};
