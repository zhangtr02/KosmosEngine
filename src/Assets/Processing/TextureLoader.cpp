#include "TextureLoader.h"
#include "Assets/CookedFile.h"
#include "Assets/TextureSerializer.h"
#include "Core/JobSystem.h"
#include <algorithm>
#include <array>
#include <future>

void TextureLoader::load(std::span<const TextureSource> sources,
                         std::span<const Material> materials, bool supportsBC,
                         uint32_t maxDimension, const ImportProgress& progress,
                         const Consumer& consume, const Consumer& prepare)
{
    const bool cooked = std::ranges::any_of(sources,
                                            [](const TextureSource& s)
                                            {
                                                return s.encoding == TextureEncoding::Cooked;
                                            });
    if (cooked && !supportsBC)
        throw std::runtime_error("Cooked textures require Vulkan BC support");
    const auto settings = cooked ? std::vector<TextureBuildSettings>{}
                                 : textureSettings(sources, materials, supportsBC);
    const auto read = [&](size_t index)
    {
        if (!cooked)
            return cache_.load(sources[index], settings[index], maxDimension, jobs_);
        const auto& source = sources[index];
        TextureData texture;
        if (source.hasImage())
        {
            auto data =
                CookedFile::read(source.path, TextureSerializer::version,
                                 TextureSerializer::maxPixelBytes + TextureSerializer::headerBytes);
            texture = TextureSerializer::decode(std::move(data), maxDimension);
        }
        return TextureCache::Result{std::move(texture), TextureCache::Status::Bypass};
    };
    const auto decode = [&](size_t index)
    {
        auto result = read(index);
        if (prepare)
            prepare(index, result.texture);
        return result;
    };
    // Only the consumer updates batch counters, never the concurrent decoders.
    const auto deliver = [&](size_t index, const TextureCache::Result& result)
    {
        if (cooked)
        {
            consume(index, result.texture);
            return;
        }
        using Status = TextureCache::Status;
        if (result.status == Status::Hit)
            ++stats_.hits;
        else if (result.status == Status::Bypass)
            stats_.bypassed += sources[index].hasImage();
        else
        {
            ++stats_.misses;
            stats_.writeFailures += result.status == Status::WriteFailed;
        }
        consume(index, result.texture);
    };
    const auto report = [&]
    {
        if (progress)
            progress(ImportStage::UploadingTextures);
    };

    // With only two workers, prefetch would leave one decoding while the other
    // waits. Decode locally so both can share the expensive block compression.
    const bool prefetch =
        jobs_.stats().workers > 2 && std::ranges::count_if(sources, &TextureSource::hasImage) >= 2;

    // Limit decoded images in flight. Only the caller consumes them, in source order.
    std::array<std::future<TextureCache::Result>, 4> pending;
    size_t next = 0;
    try
    {
        for (size_t i = 0; i < sources.size(); ++i)
        {
            report();
            while (prefetch && next < sources.size() && next - i < pending.size())
            {
                auto job = jobs_.trySubmit(
                    [&, index = next]
                    {
                        return decode(index);
                    });
                if (!job.valid())
                    break;
                pending[next % pending.size()] = std::move(job);
                ++next;
            }

            // With no idle worker and no outstanding job, decode on the caller.
            auto& slot = pending[i % pending.size()];
            auto result = slot.valid() ? slot.get() : decode(next++);
            report();
            deliver(i, result);
        }
    }
    catch (...)
    {
        // Futures do not join on destruction. Finish users of the borrowed sources
        // and callbacks before propagating cancellation, decode or upload errors.
        for (auto& job : pending)
            if (job.valid())
                job.wait();
        throw;
    }
}
