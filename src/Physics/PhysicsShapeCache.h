#pragma once

#include "Assets/ModelHandle.h"
#include <future>
#include <map>
#include <string>

struct PhysicsMesh;

// One immutable shape per model. Only the worker reads the geometry, only the main thread
// touches the cache. Limit concurrent builds to one to bound temporary memory use.
class PhysicsShapeCache
{
  public:
    struct Entry
    {
        std::shared_ptr<const PhysicsMesh> mesh;
        size_t triangles = 0;
        size_t bytes = 0;
        double buildSeconds = 0;
        std::string error;
    };

    void poll();
    // False while queued or building. A finished entry holds either a mesh or an error.
    bool request(const ModelHandle& model);
    const Entry* find(ModelId id) const;
    void release(ModelId id) { entries_.erase(id); }

  private:
    std::map<ModelId, Entry> entries_;
    ModelId building_;
    std::future<Entry> job_;
};
