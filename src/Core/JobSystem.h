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
    struct Stats
    {
        size_t workers;
        size_t queued;
        size_t active;
        size_t completed;
    };

    static size_t defaultWorkerCount();
    explicit JobSystem(size_t workerCount = defaultWorkerCount());
    ~JobSystem();
    Stats stats() const;

    // Keep results and exceptions on the future. Nested submits run inline so even a
    // single worker can safely wait for its own child.
    template <class F> auto submit(F&& function)
    {
        return schedule(std::forward<F>(function), false);
    }

    // Reserve an idle worker, even from inside a job. An invalid future means no
    // capacity was available and the callable was not run.
    template <class F> auto trySubmit(F&& function)
    {
        return schedule(std::forward<F>(function), true);
    }

    // Synchronous. The caller participates and all [begin, end) ranges finish before return.
    void parallelFor(size_t count, size_t grain, const std::function<void(size_t, size_t)>& range);

  private:
    template <class F> auto schedule(F&& function, bool idleOnly)
    {
        using Result = std::invoke_result_t<std::decay_t<F>&>;
        auto task = std::make_shared<std::packaged_task<Result()>>(std::forward<F>(function));
        auto result = task->get_future();
        auto run = [task]
        {
            (*task)();
        };
        if (!idleOnly && currentPool_ == this)
            run();
        else if (!enqueue(std::move(run), idleOnly))
            return std::future<Result>{};
        return result;
    }

    using Task = std::function<void()>;
    bool enqueue(Task task, bool idleOnly);
    void runWorker(std::stop_token stop);

    static thread_local JobSystem* currentPool_;
    const size_t workerCount_;
    mutable std::mutex mutex_;
    std::condition_variable_any ready_;
    std::deque<Task> queue_;
    size_t active_ = 0;
    size_t completed_ = 0;
    bool stopping_ = false;
    // Joined first, while the queue and synchronization objects are still alive.
    std::vector<std::jthread> workers_;
};
