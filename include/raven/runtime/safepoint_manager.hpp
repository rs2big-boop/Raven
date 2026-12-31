#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <vector>

namespace raven {

enum class MutatorState : uint8_t {
    Running,
    AtSafepoint,
    InNativeBlocked
};

/**
 * @brief Coordinates Stop-The-World (STW) safepoints and Native Thread Parking
 * without deadlocks (ADR 0008.2 §4).
 */
class SafepointManager {
public:
    static SafepointManager& instance() {
        static SafepointManager mgr;
        return mgr;
    }

    void register_thread(std::thread::id tid = std::this_thread::get_id()) {
        if (tid != std::this_thread::get_id()) {
            throw std::invalid_argument("SafepointManager: cannot register non-current thread.");
        }
        std::unique_lock<std::mutex> lock(mtx_);
        // A callback can re-enter the VM on an already registered thread.
        // Suspend the outer registration rather than replacing it.
        auto [it, inserted] = thread_states_.try_emplace(tid);
        if (!inserted) it->second.suspended.push_back(it->second.state);
        if (safepoint_requested_.load(std::memory_order_acquire)) {
            it->second.state = MutatorState::AtSafepoint;
            cv_gc_.notify_all();
            cv_mutator_.wait(lock, [this]() {
                return !safepoint_requested_.load(std::memory_order_acquire);
            });
        }
        thread_states_[tid].state = MutatorState::Running;
    }

    void unregister_thread(std::thread::id tid = std::this_thread::get_id()) {
        if (tid != std::this_thread::get_id()) {
            throw std::invalid_argument("SafepointManager: cannot unregister non-current thread.");
        }
        std::unique_lock<std::mutex> lock(mtx_);
        auto it = thread_states_.find(tid);
        if (it == thread_states_.end()) return;
        if (it->second.suspended.empty()) {
            thread_states_.erase(it);
            cv_gc_.notify_all();
            return;
        }
        // On callback return, the outer mutator still exists. Do not resume
        // it while a different thread owns a stop-the-world pause.
        const auto previous = it->second.suspended.back();
        it->second.suspended.pop_back();
        if (safepoint_requested_.load(std::memory_order_acquire)) {
            it->second.state = MutatorState::AtSafepoint;
            cv_gc_.notify_all();
            cv_mutator_.wait(lock, [this]() {
                return !safepoint_requested_.load(std::memory_order_acquire);
            });
        }
        if (auto resumed = thread_states_.find(tid); resumed != thread_states_.end()) {
            resumed->second.state = previous;
        }
    }

    /**
     * @brief Called by mutator thread before entering blocking native I/O / sleep.
     * Transitions state to InNativeBlocked; GC treats this thread's roots as frozen
     * and proceeds with STW without waiting.
     */
    void enter_native(std::thread::id tid = std::this_thread::get_id()) {
        if (tid != std::this_thread::get_id()) {
            throw std::invalid_argument("SafepointManager: cannot enter native on non-current thread.");
        }
        std::lock_guard<std::mutex> lock(mtx_);
        auto it = thread_states_.find(tid);
        if (it != thread_states_.end()) {
            it->second.state = MutatorState::InNativeBlocked;
            if (safepoint_requested_.load(std::memory_order_relaxed)) {
                cv_gc_.notify_all();
            }
        }
    }

    /**
     * @brief Called by mutator thread upon returning from blocking native I/O.
     * If a safepoint is currently active, the thread parks until GC resumes.
     */
    void exit_native(std::thread::id tid = std::this_thread::get_id()) {
        if (tid != std::this_thread::get_id()) {
            throw std::invalid_argument("SafepointManager: cannot exit native on non-current thread.");
        }
        std::unique_lock<std::mutex> lock(mtx_);
        auto it = thread_states_.find(tid);
        if (it == thread_states_.end()) return;

        if (safepoint_requested_.load(std::memory_order_acquire)) {
            it->second.state = MutatorState::AtSafepoint;
            cv_gc_.notify_all();
            cv_mutator_.wait(lock, [this]() {
                return !safepoint_requested_.load(std::memory_order_acquire);
            });
        }
        // Other registrations may rehash the map while the lock is released.
        if (auto resumed = thread_states_.find(tid); resumed != thread_states_.end()) {
            resumed->second.state = MutatorState::Running;
        }
    }

    /**
     * @brief Polled at loop back-edges and function call sites.
     * Extremely fast path: single atomic load when no safepoint is requested.
     */
    void poll_safepoint(std::thread::id tid = std::this_thread::get_id()) {
        if (tid != std::this_thread::get_id()) {
            throw std::invalid_argument("SafepointManager: cannot poll safepoint for non-current thread.");
        }
        if (!safepoint_requested_.load(std::memory_order_acquire)) {
            return;
        }

        std::unique_lock<std::mutex> lock(mtx_);
        auto it = thread_states_.find(tid);
        if (it == thread_states_.end()) return;

        it->second.state = MutatorState::AtSafepoint;
        cv_gc_.notify_all();

        cv_mutator_.wait(lock, [this]() {
            return !safepoint_requested_.load(std::memory_order_acquire);
        });

        // Other registrations may rehash the map while the lock is released.
        if (auto resumed = thread_states_.find(tid); resumed != thread_states_.end()) {
            resumed->second.state = MutatorState::Running;
        }
    }

    /**
     * @brief Initiated by GC coordinator to begin an STW pause.
     * Serializes concurrent GC requests, enforces Single-GC-Owner semantics,
     * tracks generation epochs to prevent ABA hazards, and supports deadline timeouts.
     * @param timeout Maximum duration to wait for all mutator threads to park.
     */
    void request_safepoint(std::chrono::milliseconds timeout = std::chrono::milliseconds(5000)) {
        std::unique_lock<std::mutex> lock(mtx_);

        const auto caller = std::this_thread::get_id();
        if (safepoint_requested_.load(std::memory_order_acquire) && active_gc_owner_ == caller) {
            throw std::runtime_error("SafepointManager: recursive GC request by active owner.");
        }

        // A registered mutator calling gc_collect is itself stopped while
        // coordinating collection. Park it before waiting for another owner,
        // otherwise each coordinator can wait for the other to reach a safepoint.
        std::optional<MutatorState> caller_state;
        if (auto it = thread_states_.find(caller); it != thread_states_.end()) {
            caller_state = it->second.state;
            it->second.state = MutatorState::AtSafepoint;
            cv_gc_.notify_all();
        }
        cv_coordinator_.wait(lock, [this]() {
            return !safepoint_requested_.load(std::memory_order_acquire);
        });

        // Claim ownership of this safepoint session.
        active_gc_owner_ = caller;
        owner_previous_state_ = caller_state;
        safepoint_epoch_++;
        safepoint_requested_.store(true, std::memory_order_release);

        // 3. Wait with timeout for all registered mutators to park or block in native
        bool ok = cv_gc_.wait_for(lock, timeout, [this]() {
            for (const auto& [tid, thread] : thread_states_) {
                if (thread.state == MutatorState::Running) {
                    return false;
                }
            }
            return true;
        });

        if (!ok) {
            // Collect unparked threads for diagnostics
            std::string offenders;
            for (const auto& [tid, thread] : thread_states_) {
                if (thread.state == MutatorState::Running) {
                    offenders += "[tid " + std::to_string(std::hash<std::thread::id>{}(tid)) + "] ";
                }
            }
            // Teardown aborted session
            restore_owner_state();
            active_gc_owner_ = std::thread::id{};
            safepoint_requested_.store(false, std::memory_order_release);
            cv_mutator_.notify_all();
            cv_coordinator_.notify_one();
            throw std::runtime_error("SafepointManager: timeout waiting for mutator threads to park: " + offenders);
        }
    }

    /**
     * @brief Initiated by GC coordinator to resume all mutators after STW pause.
     * Validates that only the owning GC thread can resume mutators.
     */
    void resume_mutators() {
        std::lock_guard<std::mutex> lock(mtx_);
        if (!safepoint_requested_.load(std::memory_order_acquire)) {
            return;
        }

        // Validate Single-GC-Owner contract
        if (active_gc_owner_ != std::thread::id{} &&
            active_gc_owner_ != std::this_thread::get_id()) {
            throw std::runtime_error("SafepointManager: resume_mutators called by non-owner thread.");
        }

        restore_owner_state();
        active_gc_owner_ = std::thread::id{};
        safepoint_requested_.store(false, std::memory_order_release);
        cv_mutator_.notify_all();
        cv_coordinator_.notify_one(); // Wake up next queued coordinator if any
    }

    uint64_t safepoint_epoch() const noexcept {
        std::lock_guard<std::mutex> lock(mtx_);
        return safepoint_epoch_;
    }

    std::thread::id active_gc_owner() const noexcept {
        std::lock_guard<std::mutex> lock(mtx_);
        return active_gc_owner_;
    }

    bool is_safepoint_requested() const noexcept {
        return safepoint_requested_.load(std::memory_order_acquire);
    }

    size_t registered_thread_count() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return thread_states_.size();
    }

    size_t parked_thread_count() const {
        std::lock_guard<std::mutex> lock(mtx_);
        size_t count = 0;
        for (const auto& [tid, thread] : thread_states_) {
            if (thread.state == MutatorState::AtSafepoint || thread.state == MutatorState::InNativeBlocked) {
                count++;
            }
        }
        return count;
    }

    MutatorState get_thread_state(std::thread::id tid) const {
        std::lock_guard<std::mutex> lock(mtx_);
        auto it = thread_states_.find(tid);
        return (it != thread_states_.end()) ? it->second.state : MutatorState::Running;
    }

    void reset() {
        std::lock_guard<std::mutex> lock(mtx_);
        safepoint_requested_.store(false, std::memory_order_release);
        active_gc_owner_ = std::thread::id{};
        owner_previous_state_.reset();
        thread_states_.clear();
        cv_coordinator_.notify_all();
        cv_mutator_.notify_all();
    }

private:
    SafepointManager() : safepoint_requested_(false) {}

    struct ThreadRegistration {
        MutatorState state = MutatorState::Running;
        std::vector<MutatorState> suspended;
    };

    // Requires mtx_. Restore the owner only if it was registered on entry.
    void restore_owner_state() {
        if (owner_previous_state_) {
            if (auto it = thread_states_.find(active_gc_owner_); it != thread_states_.end()) {
                it->second.state = *owner_previous_state_;
            }
        }
        owner_previous_state_.reset();
    }

    mutable std::mutex mtx_;
    std::condition_variable cv_gc_;
    std::condition_variable cv_mutator_;
    std::condition_variable cv_coordinator_;
    std::atomic<bool> safepoint_requested_{false};
    std::thread::id active_gc_owner_{};
    uint64_t safepoint_epoch_{0};
    std::optional<MutatorState> owner_previous_state_;
    std::unordered_map<std::thread::id, ThreadRegistration> thread_states_;
};

} // namespace raven
