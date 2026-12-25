#include "JobSystem.h"
#include <algorithm>
#include <atomic>
#include <stdexcept>

thread_local JobSystem* JobSystem::currentPool_ = nullptr;

size_t JobSystem::defaultWorkerCount()
{
    const auto threads = std::thread::hardware_concurrency();
    return threads > 2 ? std::min(threads - 2, 12u) : 1;
}

JobSystem::JobSystem(size_t workerCount) : workerCount_(std::max<size_t>(1, workerCount))
{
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

JobSystem::Stats JobSystem::stats() const
{
    std::lock_guard lock(mutex_);
    return {workerCount_, queue_.size(), active_, completed_};
}

bool JobSystem::enqueue(Task task, bool idleOnly)
{
    {
        std::lock_guard lock(mutex_);
        // Reserve capacity under the queue lock. A worker waiting for a helper
        // must never depend on freeing its own slot to run that helper.
        if (idleOnly && (stopping_ || active_ + queue_.size() >= workerCount_))
            return false;
        queue_.push_back(std::move(task));
    }
    ready_.notify_one();
    return true;
}

void JobSystem::runWorker(std::stop_token stop)
{
    currentPool_ = this;
    for (;;)
    {
        Task task;
        {
            std::unique_lock lock(mutex_);
            ready_.wait(lock, stop,
                        [this]
                        {
                            return !queue_.empty();
                        });
            if (queue_.empty())
                return; // Shutdown drains all previously submitted jobs.
            task = std::move(queue_.front());
            queue_.pop_front();
            ++active_;
        }
        task();
        std::lock_guard lock(mutex_);
        --active_;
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

    const size_t available = workerCount_ - (currentPool_ == this ? 1 : 0);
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
