#include "TextureLoader.h"
#include <algorithm>
#include <array>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <optional>
#include <thread>

void loadTextures(std::span<const TextureSource> sources, uint32_t maxDimension,
                  const ImportProgress& progress, const TextureConsumer& consume)
{
    const auto decode = [&](size_t index)
    {
        const auto& source = sources[index];
        return source.hasImage() ? decodeTexture(source, maxDimension) : DecodedTexture{};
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
            consume(i, decode(i));
        }
        return;
    }

    // A slot is reserved from the start of decoding until the caller has
    // consumed its pixels. Later textures can finish first without reordering.
    std::array<std::optional<DecodedTexture>, 4> slots;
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
        consume(i, *slot);
        slot.reset();
        lock.lock();
        ++consumed;
        changed.notify_all();
    }
}
