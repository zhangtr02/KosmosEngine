#include "TextureLoader.h"
#include "Assets/CookedFile.h"
#include "Assets/TextureSerializer.h"
#include <algorithm>
#include <array>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <optional>
#include <thread>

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
            return cache_.load(sources[index], settings[index], maxDimension);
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

    if (std::ranges::count_if(sources, &TextureSource::hasImage) < 2)
    {
        for (size_t i = 0; i < sources.size(); ++i)
        {
            report();
            deliver(i, decode(i));
        }
        return;
    }

    // A slot is reserved from the start of decoding until the caller has
    // consumed its pixels. Later textures can finish first without reordering.
    std::array<std::optional<TextureCache::Result>, 4> slots;
    size_t next = 0, consumed = 0;
    std::mutex mutex;
    std::condition_variable_any changed;
    std::exception_ptr failure;
    const auto worker = [&](std::stop_token stop)
    {
        try
        {
            while (!stop.stop_requested())
            {
                std::unique_lock lock(mutex);
                changed.wait(lock, stop,
                             [&]
                             {
                                 return failure || next == sources.size() ||
                                        next - consumed < slots.size();
                             });
                if (stop.stop_requested() || failure || next == sources.size())
                    return;
                const size_t index = next++;
                lock.unlock();
                auto texture = decode(index);
                lock.lock();
                slots[index % slots.size()] = std::move(texture);
                changed.notify_all();
            }
        }
        catch (...)
        {
            std::lock_guard lock(mutex);
            failure = std::current_exception();
            changed.notify_all();
        }
    };

    // jthread also stops and joins on cancellation or an upload error.
    std::jthread first(worker), second(worker);
    for (size_t i = 0; i < sources.size(); ++i)
    {
        report();
        std::unique_lock lock(mutex);
        auto& slot = slots[i % slots.size()];
        changed.wait(lock,
                     [&]
                     {
                         return failure || slot.has_value();
                     });
        if (failure)
            std::rethrow_exception(failure);
        lock.unlock();
        deliver(i, *slot);
        slot.reset();
        lock.lock();
        ++consumed;
        changed.notify_all();
    }
}
