#pragma once

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <exception>
#include <functional>
#include <limits>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <thread>
#include <vector>

namespace raven::concurrency {

using WorkItem = std::function<void()>;

/**
 * @brief M:N Worker Pool Task Scheduler for lightweight async tasks.
 *
 * Runs thousands of green concurrent tasks across a fixed set of worker
 * threads matching hardware concurrency, preventing OS thread exhaustion.
 */
class TaskScheduler {
public:
    static TaskScheduler& instance() {
        static TaskScheduler scheduler(std::max(2u, std::thread::hardware_concurrency()));
        return scheduler;
    }

    explicit TaskScheduler(size_t workers) {
        if (workers == 0) throw std::invalid_argument("TaskScheduler requires at least one worker.");
        workers_.reserve(workers);
        try {
            for (size_t i = 0; i < workers; i++) {
                workers_.emplace_back([this]() { worker_loop(); });
            }
        } catch (...) {
            shutdown(); // Join successfully created workers if construction fails.
            throw;
        }
        worker_count_.store(workers_.size(), std::memory_order_release);
    }

    ~TaskScheduler() {
        shutdown();
    }

    void submit(WorkItem task) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!running_) throw std::runtime_error("TaskScheduler is shut down.");
            if (active_tasks_ == std::numeric_limits<int>::max()) {
                throw std::runtime_error("TaskScheduler task capacity exceeded.");
            }
            queue_.push(std::move(task));
            ++active_tasks_;
        }
        cv_.notify_one();
    }

    // Wait for all submitted work to finish. If tasks threw, the first
    // exception is delivered to one waiter, after the queue has drained.
    void wait_all() {
        if (current_worker_ == this) {
            throw std::logic_error("A scheduler worker cannot wait for itself.");
        }
        std::exception_ptr failure;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            idle_cv_.wait(lock, [this]() { return active_tasks_ == 0 && queue_.empty(); });
            failure = std::move(first_failure_);
            first_failure_ = nullptr;
        }
        if (failure) std::rethrow_exception(failure);
    }

    // Stop accepting work, drain all already accepted tasks, then join.
    // Concurrent external callers serialize here; shutdown is idempotent.
    void shutdown() {
        if (current_worker_ == this) {
            throw std::logic_error("A scheduler worker cannot shut down its own pool.");
        }
        std::lock_guard<std::mutex> shutdown_lock(shutdown_mutex_);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            running_ = false;
        }
        // Changing the wait predicate while holding mutex_ prevents a
        // waiter from missing this notification as it enters cv_.wait().
        cv_.notify_all();
        for (auto& w : workers_) {
            if (w.joinable()) w.join();
        }
        workers_.clear();
        worker_count_.store(0, std::memory_order_release);
    }

    size_t worker_count() const { return worker_count_.load(std::memory_order_acquire); }
    int active_tasks() const { return active_tasks_.load(); }

private:
    void worker_loop() {
        current_worker_ = this;
        for (;;) {
            WorkItem task;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [this]() { return !queue_.empty() || !running_; });
                if (queue_.empty()) break; // Shutdown and all queued work completed.
                task = std::move(queue_.front());
                queue_.pop();
            }
            std::exception_ptr failure;
            try {
                task();
            } catch (...) {
                failure = std::current_exception();
            }
            // Release captures before announcing completion to wait_all().
            task = {};
            bool idle;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (failure && !first_failure_) first_failure_ = std::move(failure);
                // The idle predicate must be updated under the same mutex
                // used by idle_cv_.wait; an atomic alone permits lost wakes.
                idle = --active_tasks_ == 0;
            }
            if (idle) idle_cv_.notify_all();
        }
        current_worker_ = nullptr;
    }

    inline static thread_local TaskScheduler* current_worker_ = nullptr;
    std::vector<std::thread> workers_;
    std::queue<WorkItem> queue_;
    std::mutex mutex_;
    std::mutex shutdown_mutex_;
    std::condition_variable cv_;
    std::condition_variable idle_cv_;
    bool running_ = true; // Guarded by mutex_.
    std::exception_ptr first_failure_; // Guarded by mutex_.
    std::atomic<int> active_tasks_{0};
    std::atomic<size_t> worker_count_{0};
};

} // namespace raven::concurrency
