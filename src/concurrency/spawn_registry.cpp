#include "raven/concurrency/spawn_registry.hpp"
#include <chrono>
#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace raven::concurrency {
namespace {
void join_or_detach_self(std::thread& t){
    if(!t.joinable())return;
    if(t.get_id()==std::this_thread::get_id())t.detach();else t.join();
}
}
void SpawnRegistry::launch(std::function<void()> task){
    if(!task)throw std::invalid_argument("Cannot launch an empty worker.");
    reap_finished();
    auto completion=std::make_shared<Completion>();
    std::lock_guard lock(mtx_);
    // Reserve ownership before starting any joinable thread; allocation
    // failure cannot destroy a newly started, unowned std::thread.
    threads_.emplace_back();
    try{
        threads_.back().completion=completion;
        threads_.back().thread=std::thread([fn=std::move(task),completion]() mutable {
            try{fn();}
            catch(const std::exception& e){std::cerr<<"[worker] "<<e.what()<<'\n';}
            catch(...){std::cerr<<"[worker] Uncaught exception\n";}
            fn={}; // release task captures before signaling completion
            completion->finish();
        });
    }catch(...){threads_.pop_back();throw;}
}
void SpawnRegistry::add(std::thread t){
    try{
        std::lock_guard lock(mtx_);threads_.emplace_back();threads_.back().thread=std::move(t);
    }catch(...){if(t.joinable())t.detach();throw;}
}
std::size_t SpawnRegistry::reap_finished(){
    std::vector<Record> ready;
    {
        std::lock_guard lock(mtx_);
        const auto count=std::count_if(threads_.begin(),threads_.end(),[](const auto& record){
            return record.completion&&record.completion->done.load(std::memory_order_acquire);
        });
        if(!count)return 0;
        // Completion flags can change while holding the registry lock;
        // reserve the upper bound only when there is work to reap.
        ready.reserve(threads_.size());
        for(std::size_t i=0;i<threads_.size();){
            if(threads_[i].completion&&threads_[i].completion->done.load(std::memory_order_acquire)){
                ready.push_back(std::move(threads_[i]));
                if(i+1<threads_.size())threads_[i]=std::move(threads_.back());
                threads_.pop_back();
            }else ++i;
        }
    }
    for(auto& r:ready)join_or_detach_self(r.thread);
    return ready.size();
}
std::size_t SpawnRegistry::pending_count(){std::lock_guard lock(mtx_);return threads_.size();}
void SpawnRegistry::join_all(int64_t timeout_ms){
    const bool infinite=timeout_ms<0;
    using Clock=std::chrono::steady_clock;
    // Bound the duration before adding it to a clock time point.
    const auto deadline=infinite?Clock::time_point::max():Clock::now()+std::chrono::milliseconds(std::min<std::int64_t>(timeout_ms,86400000LL));
    while(true){
        std::vector<Record> batch;
        struct DetachRemainder{std::vector<Record>& records;~DetachRemainder(){
            for(auto& record:records)if(record.thread.joinable())record.thread.detach();
        }} detach{batch};
        {
            std::lock_guard lock(mtx_);
            if(threads_.empty())return;
            batch.swap(threads_);
        }
        // Never hold registry mutex while waiting: a worker can itself spawn.
        for(auto& r:batch){
            auto& t=r.thread;if(!t.joinable())continue;
            if(t.get_id()==std::this_thread::get_id()){t.detach();continue;}
            if(infinite){t.join();continue;}
            if(r.completion){
                std::unique_lock lock(r.completion->mutex);
                const bool done=r.completion->cv.wait_until(lock,deadline,[&]{return r.completion->done.load(std::memory_order_acquire);});
                lock.unlock();
                if(done)t.join();else t.detach();
            }else if(Clock::now()>=deadline)t.detach();
            else{
                // Legacy threads cannot be inspected before joining.
                auto completion=std::make_shared<Completion>();
                auto owned=std::make_shared<std::thread>(std::move(t));
                std::thread waiter;
                try{waiter=std::thread([owned,completion]{owned->join();completion->finish();});}
                catch(...){if(owned->joinable())owned->detach();throw;}
                std::unique_lock lock(completion->mutex);
                const bool done=completion->cv.wait_until(lock,deadline,[&]{return completion->done.load(std::memory_order_acquire);});
                lock.unlock();if(done)waiter.join();else waiter.detach();
            }
        }
        if(!infinite&&Clock::now()>=deadline)return;
    }
}
SpawnRegistry::~SpawnRegistry(){
    std::lock_guard lock(mtx_);
    for(auto& r:threads_)if(r.thread.joinable())r.thread.detach();
}
}
