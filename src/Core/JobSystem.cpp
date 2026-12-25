#include "JobSystem.h"
#include <algorithm>
#include <atomic>
#include <stdexcept>

thread_local JobSystem* JobSystem::currentPool_ = nullptr;
thread_local JobSystem::Priority JobSystem::currentPriority_ = Priority::Frame;

size_t JobSystem::defaultWorkerCount()
{
    const auto threads = std::thread::hardware_concurrency();
    return threads > 2 ? std::min(threads - 2, 12u) : 1;
}

JobSystem::JobSystem(size_t workerCount) : JobSystem(Config{workerCount}) {}

JobSystem::JobSystem(Config config)
    : workerCount_(config.workers ? config.workers : defaultWorkerCount()),
      backgroundLimit_(config.backgroundLimit ? std::min(config.backgroundLimit, workerCount_)
                                              : std::max<size_t>(1, workerCount_ / 3)),
      frameLimit_(config.frameLimit ? std::min(config.frameLimit, workerCount_)
                                    : std::clamp<size_t>(workerCount_ - backgroundLimit_, 1, 8))
{
    setMode(config.mode);
    workers_.reserve(workerCount_);
    for (size_t i = 0; i < workerCount_; ++i)
        workers_.emplace_back(
            [this](std::stop_token stop)
            {
                runWorker(stop);
            });
}

JobSystem::~JobSystem()
{
    {
        std::lock_guard lock(mutex_);
        // Jobs still draining the queue must not wait on workers that have exited.
        stopping_ = true;
    }
    for (auto& worker : workers_)
        worker.request_stop();
}

void JobSystem::setMode(Mode mode)
{
    {
        std::lock_guard lock(mutex_);
        frame_.limit = mode == Mode::Interactive ? frameLimit_ : workerCount_;
        background_.limit = mode == Mode::Interactive ? backgroundLimit_ : workerCount_;
    }
    ready_.notify_all();
}

JobSystem::Stats JobSystem::stats() const
{
    std::lock_guard lock(mutex_);
    return {workerCount_, completed_, frame_.stats(), background_.stats()};
}

size_t JobSystem::workerLimit() const
{
    std::lock_guard lock(mutex_);
    return priority() == Priority::Frame ? frame_.limit : background_.limit;
}

bool JobSystem::enqueue(Priority priority, Task task, bool idleOnly)
{
    {
        std::lock_guard lock(mutex_);
        auto& queue = priority == Priority::Frame ? frame_ : background_;
        if (idleOnly)
        {
            // Don't let a new helper jump ahead of a pending job of equal or higher priority.
            if (stopping_ || !queue.pending.empty() || queue.reserved() >= queue.limit ||
                frame_.reserved() + background_.reserved() >= workerCount_ ||
                (priority == Priority::Background && !frame_.pending.empty() &&
                 frame_.reserved() < frame_.limit))
                return false;
            queue.helpers.push_back(std::move(task));
        }
        else
            queue.pending.push_back(std::move(task));
    }
    ready_.notify_one();
    return true;
}

// Under mutex_. A parent may already be waiting for a reserved helper. Even a
// mode change must not let ordinary work take its slot or strand it behind a limit.
JobSystem::Queue* JobSystem::nextQueue()
{
    const bool free = frame_.reserved() + background_.reserved() < workerCount_;
    for (auto* queue : {&frame_, &background_})
        if (!queue->helpers.empty() ||
            (free && queue->active < queue->limit && !queue->pending.empty()))
            return queue;
    return nullptr;
}

void JobSystem::runWorker(std::stop_token stop)
{
    currentPool_ = this;
    for (;;)
    {
        Task task;
        Queue* queue;
        {
            std::unique_lock lock(mutex_);
            ready_.wait(lock, stop,
                        [this]
                        {
                            return nextQueue() != nullptr;
                        });
            queue = nextQueue();
            if (!queue)
                return; // Shutdown drains previously submitted work.
            auto& tasks = queue->helpers.empty() ? queue->pending : queue->helpers;
            task = std::move(tasks.front());
            tasks.pop_front();
            ++queue->active;
        }
        task();
        std::lock_guard lock(mutex_);
        --queue->active;
        ++completed_;
    }
}

void JobSystem::parallelFor(size_t count, size_t grain,
                            const std::function<void(size_t, size_t)>& range)
{
    if (!grain)
        throw std::invalid_argument("Job grain must be positive");
    if (!count)
        return;
    if (count <= grain)
    {
        range(0, count);
        return;
    }

    const size_t blocks = 1 + (count - 1) / grain;
    std::atomic<size_t> next{0};
    const auto runBlock = [&]
    {
        const size_t block = next.fetch_add(1, std::memory_order_relaxed);
        if (block >= blocks)
            return false;
        const size_t begin = block * grain;
        range(begin, begin + std::min(grain, count - begin));
        return true;
    };
    const auto assist = [&]
    {
        while (runBlock())
        {
        }
    };

    const size_t available = workerLimit() - (currentPool_ == this ? 1 : 0);
    const size_t helpers = std::min(available, blocks - 1);
    std::vector<std::future<void>> results;
    results.reserve(helpers);
    try
    {
        // A concurrent loop may release workers partway through this one. Only
        // the caller recruits helpers, and it always does useful work between attempts.
        do
        {
            while (results.size() < helpers && next.load(std::memory_order_relaxed) < blocks - 1)
            {
                auto result = trySubmit(assist);
                if (!result.valid())
                    break;
                results.push_back(std::move(result));
            }
        } while (runBlock());
    }
    catch (...)
    {
        for (auto& result : results)
            result.wait();
        throw;
    }
    // No helper may outlive the stack even if one of the callbacks threw.
    for (auto& result : results)
        result.wait();
    for (auto& result : results)
        result.get();
}
