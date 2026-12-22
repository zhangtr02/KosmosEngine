#include "TexturePool.h"

void TexturePool::beginFrame()
{
    ++frame_;
    stats_ = {};
    constexpr uint64_t maxIdleFrames = 60;
    for (auto it = entries_.begin(); it != entries_.end();)
    {
        if (frame_ - it->lastFrame > maxIdleFrames)
        {
            context_.destroyImage(it->image);
            it = entries_.erase(it);
        }
        else
        {
            stats_.bytes += it->image.bytes;
            ++it;
        }
    }
}

uint32_t TexturePool::acquire(const TextureDesc& desc)
{
    uint32_t slot = 0;
    while (slot < entries_.size() && (entries_[slot].inUse || entries_[slot].desc != desc))
        ++slot;
    if (slot == entries_.size())
    {
        auto& entry = entries_.emplace_back();
        entry.image = context_.createImage(desc.extent, desc.format, desc.usage, desc.aspect, 1,
                                           desc.samples);
        entry.desc = desc;
        stats_.bytes += entry.image.bytes;
    }

    auto& entry = entries_[slot];
    ++stats_.logical;
    if (entry.lastFrame != frame_)
        ++stats_.physical;
    entry.lastFrame = frame_;
    entry.inUse = true;
    return slot;
}

void TexturePool::clear()
{
    for (auto& entry : entries_)
        context_.destroyImage(entry.image);
    entries_.clear();
    stats_ = {};
}
