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
        // A frame waiting on a parallel loop must not queue behind a long asset import.
        if (idleOnly && active_ + queue_.size() >= workerCount_)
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
    if (count <= grain || currentPool_ == this)
    {
        range(0, count);
        return;
    }

    const size_t blocks = 1 + (count - 1) / grain;
    std::atomic<size_t> next{0};
    const auto run = [&]
    {
        for (;;)
        {
            const size_t block = next.fetch_add(1, std::memory_order_relaxed);
            if (block >= blocks)
                return;
            const size_t begin = block * grain;
            range(begin, begin + std::min(grain, count - begin));
        }
    };
    const size_t helpers = std::min(workerCount_, blocks - 1);
    std::vector<std::future<void>> results;
    results.reserve(helpers);
    try
    {
        for (size_t i = 0; i < helpers; ++i)
        {
            auto result = schedule(run, true);
            if (!result.valid())
                break;
            results.push_back(std::move(result));
        }
        run();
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
