#pragma once

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

class JobSystem
{
  public:
    enum class Priority
    {
        Frame,
        Background
    };
    enum class Mode
    {
        Interactive,
        Throughput
    };

    struct Config
    {
        // Zero selects the automatic value. Limits count pool workers, not the main thread.
        size_t workers{};
        size_t frameLimit{};
        size_t backgroundLimit{};
        Mode mode = Mode::Interactive;
    };

    struct QueueStats
    {
        size_t queued, active, limit;
    };
    struct Stats
    {
        size_t workers, completed;
        QueueStats frame, background;
    };

    static size_t defaultWorkerCount();
    explicit JobSystem(size_t workerCount = defaultWorkerCount());
    explicit JobSystem(Config config);
    ~JobSystem();
    void setMode(Mode mode);
    Stats stats() const;
    size_t workerLimit() const;

    // New work inherits its caller's priority. Calls from outside the pool default to Frame.
    template <class F> auto submit(F&& function)
    {
        return submit(priority(), std::forward<F>(function));
    }

    template <class F> auto submit(Priority priority, F&& function)
    {
        return schedule(priority, std::forward<F>(function), false);
    }

    // Reserve both a worker and a priority slot. An invalid future means the caller
    // must do the work itself, never wait for another worker to become available.
    template <class F> auto trySubmit(F&& function)
    {
        return schedule(priority(), std::forward<F>(function), true);
    }

    // Synchronous. The caller participates and all [begin, end) ranges finish before return.
    void parallelFor(size_t count, size_t grain, const std::function<void(size_t, size_t)>& range);

  private:
    template <class F> auto schedule(Priority priority, F&& function, bool idleOnly)
    {
        using Result = std::invoke_result_t<std::decay_t<F>&>;
        auto task = std::make_shared<std::packaged_task<Result()>>(std::forward<F>(function));
        auto result = task->get_future();
        auto run = [task, priority]
        {
            const auto previous = std::exchange(currentPriority_, priority);
            (*task)(); // packaged_task stores callback exceptions in the future.
            currentPriority_ = previous;
        };
        // Nested submits run inline so even a single worker can wait for its own child.
        if (!idleOnly && currentPool_ == this)
            run();
        else if (!enqueue(priority, std::move(run), idleOnly))
            return std::future<Result>{};
        return result;
    }

    using Task = std::function<void()>;
    struct Queue
    {
        std::deque<Task> pending;
        std::deque<Task> helpers;
        size_t active{};
        size_t limit{};

        size_t reserved() const { return active + helpers.size(); }
        QueueStats stats() const { return {pending.size() + helpers.size(), active, limit}; }
    };

    Priority priority() const { return currentPool_ == this ? currentPriority_ : Priority::Frame; }
    bool enqueue(Priority priority, Task task, bool idleOnly);
    Queue* nextQueue();
    void runWorker(std::stop_token stop);

    static thread_local JobSystem* currentPool_;
    static thread_local Priority currentPriority_;
    const size_t workerCount_;
    const size_t backgroundLimit_;
    const size_t frameLimit_;
    mutable std::mutex mutex_;
    std::condition_variable_any ready_;
    Queue frame_, background_;
    size_t completed_ = 0;
    bool stopping_ = false;
    // Joined first, while the queue and synchronization objects are still alive.
    std::vector<std::jthread> workers_;
};
