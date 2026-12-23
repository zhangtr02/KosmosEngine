#include "GpuModelCache.h"
#include "Renderer/Profiling/FrameProfiler.h"
#include "Renderer/RenderQueue.h"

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

void GpuModelCache::collectGarbage()
{
    std::lock_guard lock(mutex_);
    for (auto& [id, model] : retired_)
        destroy(model);
    retired_.clear();
}

void GpuModelCache::prepareInstances(std::span<PreparedInstance> instances, FrameProfile& profile)
{
    std::lock_guard lock(mutex_);
    profile.instances = instances.size();
    for (const auto& [id, model] : models_)
    {
        ++profile.models;
        profile.modelBufferBytes += model.vertices.bytes + model.indices.bytes +
                                    model.geometryData.bytes + model.standardMaterials.bytes +
                                    model.irradiance.bytes;
        profile.modelTextureBytes += model.textureBytes + model.environment.bytes;
    }

    // Map nodes stay at stable addresses while the import worker adds other models.
    for (auto& instance : instances)
    {
        const auto it = models_.find(instance.source->model.id);
        if (it == models_.end())
            throw std::runtime_error("Scene references an unloaded model");
        const auto& model = it->second;
        instance.gpu = &model;
        instance.primitives = model.primitives;
        instance.definitions = model.materials;
        instance.indexedMaterials = model.indexedMaterials;
    }
}

void GpuModelCache::clear()
{
    collectGarbage();
    for (auto& [id, model] : models_)
        destroy(model);
    models_.clear();
}

void GpuModelCache::destroy(GpuModel& model)
{
    vkDestroyDescriptorPool(context_.device, model.pool, nullptr);
    context_.destroyBuffer(model.standardMaterials);
    context_.destroyImage(model.environment);
    context_.destroyBuffer(model.irradiance);
    for (const auto& entry : model.samplers)
        vkDestroySampler(context_.device, entry.second, nullptr);
    for (auto& texture : model.textures)
        context_.destroyImage(texture);
    context_.destroyBuffer(model.indices);
    context_.destroyBuffer(model.vertices);
    context_.destroyBuffer(model.geometryData);
}
