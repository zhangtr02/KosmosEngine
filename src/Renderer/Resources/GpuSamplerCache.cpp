#include "GpuSamplerCache.h"
#include <algorithm>

void GpuSamplerCache::initialize() { defaultSampler_ = create({}); }

VkSampler GpuSamplerCache::get(const TextureSampler& state)
{
    if (state == TextureSampler{})
        return defaultSampler_;
    std::lock_guard lock(mutex_);
    for (const auto& [key, sampler] : custom_)
        if (key == state)
            return sampler;
    // Allocate the slot before creating the Vulkan object. Never cache a failed creation.
    custom_.reserve(custom_.size() + 1);
    return custom_.emplace_back(state, create(state)).second;
}

size_t GpuSamplerCache::size() const
{
    std::lock_guard lock(mutex_);
    return custom_.size() + (defaultSampler_ != VK_NULL_HANDLE);
}

void GpuSamplerCache::destroy()
{
    for (const auto& [key, sampler] : custom_)
        vkDestroySampler(context_.device, sampler, nullptr);
    custom_.clear();
    vkDestroySampler(context_.device, defaultSampler_, nullptr);
    defaultSampler_ = VK_NULL_HANDLE;
}

VkSampler GpuSamplerCache::create(const TextureSampler& state) const
{
    const auto addressMode = [](TextureWrap wrap)
    {
        switch (wrap)
        {
        case TextureWrap::MirroredRepeat:
            return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
        case TextureWrap::ClampToEdge:
            return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        default:
            return VK_SAMPLER_ADDRESS_MODE_REPEAT;
        }
    };
    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.magFilter = state.nearestMag ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
    info.minFilter = state.nearestMin ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
    info.mipmapMode = state.mip == MipFilter::Linear ? VK_SAMPLER_MIPMAP_MODE_LINEAR
                                                     : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    info.addressModeU = addressMode(state.wrapU);
    info.addressModeV = addressMode(state.wrapV);
    info.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    // A positive clamp keeps minification active while choosing mip level zero.
    info.maxLod = state.mip == MipFilter::None ? 0.25f : VK_LOD_CLAMP_NONE;
    VkSampler handle{};
    checkVk(vkCreateSampler(context_.device, &info, nullptr, &handle), "Create material sampler");
    return handle;
}
