#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace raven::concurrency {
class SpawnRegistry {
public:
    static SpawnRegistry& instance(){static SpawnRegistry reg;return reg;}
    // Internal runtime workers report completion so finished threads can
    // be joined opportunistically rather than retaining OS thread handles.
    void launch(std::function<void()> task);
    // Legacy externally created threads are still accepted and joined by join_all.
    void add(std::thread t);
    std::size_t reap_finished();
    std::size_t pending_count();
    void join_all(int64_t timeout_ms=2000);
    ~SpawnRegistry();
private:
    struct Completion{
        std::atomic<bool> done{false};
        std::mutex mutex;
        std::condition_variable cv;
        void finish(){
            {std::lock_guard lock(mutex);done.store(true,std::memory_order_release);}
            cv.notify_all();
        }
    };
    struct Record{std::thread thread;std::shared_ptr<Completion> completion;};
    SpawnRegistry()=default;
    std::mutex mtx_;
    std::vector<Record> threads_;
};
}
