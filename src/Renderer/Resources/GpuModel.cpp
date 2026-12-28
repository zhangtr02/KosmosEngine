#include "GpuModel.h"
#include "Renderer/Profiling/FrameProfiler.h"
#include "Renderer/Scene/RenderQueue.h"

void GpuModelCache::insert(ModelId id, GpuModel&& model)
{
    std::lock_guard lock(mutex_);
    if (retired_.contains(id) || !models_.try_emplace(id, std::move(model)).second)
        throw std::logic_error("Duplicate GPU model");
}

bool GpuModelCache::release(ModelId id)
{
    std::lock_guard lock(mutex_);
    const auto it = models_.find(id);
    if (it == models_.end())
        return false;
    // Move the map node without moving the GPU resources borrowed by the current frame.
    retired_.insert(models_.extract(it));
    return true;
}

void GpuModelCache::collectGarbage(uint64_t completed)
{
    std::lock_guard lock(mutex_);
    // Retain the model's descriptors and shared resources until its last GPU use completes.
    std::erase_if(retired_,
                  [&](auto& entry)
                  {
                      if (entry.second.lastSubmission > completed)
                          return false;
                      destroy(entry.second);
                      return true;
                  });
}

void GpuModelCache::prepareInstances(std::span<PreparedInstance> instances, FrameProfile& profile,
                                     uint64_t submission)
{
    std::lock_guard lock(mutex_);
    profile.instances = instances.size();
    for (const auto& [id, model] : models_)
    {
        ++profile.models;
        profile.materials += model.materials.definitions.size();
        profile.materialSets += model.materials.descriptorCount();
        profile.modelBufferBytes += model.materials.parameters.bytes + model.irradiance.bytes;
        profile.modelTextureBytes += model.environment.bytes;
    }

    // Map nodes stay at stable addresses while the import worker adds other models.
    for (auto& instance : instances)
    {
        const auto it = models_.find(instance.source->model.id);
        if (it == models_.end())
            throw std::runtime_error("Scene references an unloaded model");
        auto& model = it->second;
        model.lastSubmission = submission;
        instance.gpu = &model;
        instance.primitives = model.primitives;
        instance.definitions = model.materials.definitions;
        instance.indexedMaterials = model.materials.indexed;
    }
}

void GpuModelCache::clear()
{
    collectGarbage(UINT64_MAX);
    for (auto& [id, model] : models_)
        destroy(model);
    models_.clear();
}

void GpuModelCache::destroy(GpuModel& model)
{
    model.materials.destroy(context_, textures_);
    geometry_.release(model.geometry);
    context_.destroyImage(model.environment);
    context_.allocator.destroyBuffer(model.irradiance);
}
