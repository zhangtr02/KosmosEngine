#pragma once

#include "Assets/Cache/DerivedDataCache.h"
#include "Assets/Model/ModelHandle.h"
#include <future>
#include <map>
#include <string>

class JobSystem;
struct PhysicsMesh;

// One immutable shape per model. Only the worker reads the geometry, only the main thread
// touches the cache. Limit concurrent builds to one to bound temporary memory use.
class PhysicsShapeCache
{
  public:
    enum class Source
    {
        Hit,
        Built,
        Cooked,
        NotStored
    };

    struct Stats
    {
        size_t hits = 0;
        size_t misses = 0;
        double buildSeconds = 0;
    };

    struct Entry
    {
        std::shared_ptr<const PhysicsMesh> mesh;
        size_t triangles = 0;
        size_t bytes = 0;
        double buildSeconds = 0;
        double totalSeconds = 0;
        Source source = Source::Built;
        std::string error;
    };

    explicit PhysicsShapeCache(JobSystem& jobs) : jobs_(jobs) {}
    ~PhysicsShapeCache();
    void setCacheDirectory(std::filesystem::path directory);
    const Stats& stats() const { return stats_; }
    void poll();
    // Null while queued or building. A finished entry holds either a mesh or an error.
    const Entry* request(const ModelHandle& model);
    const Entry* find(ModelId id) const;
    void release(ModelId id) { entries_.erase(id); }

  private:
    JobSystem& jobs_;
    DerivedDataCache cache_;
    Stats stats_;
    std::map<ModelId, Entry> entries_;
    ModelId building_;
    std::future<Entry> job_;
};
