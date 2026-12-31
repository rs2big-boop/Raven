#pragma once

// Raven Garbage Collector — Phase 1: Cycle Collector Prototype
//
// Architecture (ADR-0007: Hybrid Memory Management):
//   Phase 1 (current): Reference Counting via std::shared_ptr (automatic).
//   Phase 2 (this file): Prototype cycle detector — identifies objects whose
//     shared_ptr ref-count is > 0 but are only reachable through cycles
//     (i.e., they are unreachable from any GC root).
//   Phase 3 (future): Custom allocator + generational tracing GC.
//
// How to use:
//   1. Register GC roots via GCRegistry::add_root() / remove_root().
//   2. Call GCRegistry::collect() periodically or on demand.
//   3. collect() traces reachable objects, identifies cycle-only objects,
//      and breaks cycles by clearing their internal references.
//
// NOTE: This is a research prototype. It does not replace std::shared_ptr
//   reference counting — it supplements it by breaking reference cycles
//   that would otherwise cause memory leaks.

#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "raven/value.hpp"
#include "raven/runtime/safepoint_manager.hpp"

namespace raven {
namespace gc {

// ----------------------------------------------------------------------------
// GCStats — diagnostic counters updated by each collect() pass
// ----------------------------------------------------------------------------
struct GCStats {
    size_t tracked_arrays = 0;
    size_t tracked_maps = 0;
    size_t total_collections = 0;   // number of times collect() was called
    size_t cycles_broken    = 0;    // number of cyclic Value groups broken
    size_t objects_freed    = 0;    // approximate objects released (cycle members)
    size_t roots_traced     = 0;    // GC roots examined in last pass
};

// ----------------------------------------------------------------------------
// GCRegistry — singleton that tracks GC roots and performs cycle collection
// ----------------------------------------------------------------------------
class GCRegistry {
public:
    // Get the process-wide singleton registry.
    static GCRegistry& instance() {
        static GCRegistry inst;
        return inst;
    }

    // Add a root — a Value that is directly reachable (e.g. a global variable,
    // a stack frame's local). The root is identified by a stable pointer to the
    // Value object; the caller must call remove_root() before the Value is
    // destroyed.
    void add_root(const Value* root) {
        std::lock_guard<std::mutex> lk(mutex_);
        roots_.insert(root);
    }

    // Remove a previously registered root.
    void remove_root(const Value* root) {
        std::lock_guard<std::mutex> lk(mutex_);
        roots_.erase(root);
    }

    using RootScanner = std::function<void(std::function<void(const Value&)>)>;

    // Register a dynamic root scanner (e.g. Interpreter Environment, VM execution stack)
    void register_root_scanner(const void* key, RootScanner scanner) {
        std::lock_guard<std::mutex> lk(mutex_);
        root_scanners_[key] = std::move(scanner);
    }

    // Unregister a dynamic root scanner
    void unregister_root_scanner(const void* key) {
        std::lock_guard<std::mutex> lk(mutex_);
        root_scanners_.erase(key);
    }

    // Perform one cycle-detection pass.
    //
    // Algorithm (simplified Bacon-Rajan):
    //   1. Walk every registered root recursively.
    //   2. Record every unique ArrayPtr / MapPtr encountered.
    //   3. Among ALL known candidates (tracked via weak_ptr set), find those
    //      NOT reached from any root — those are cycle-only objects.
    //   4. Break cycles by clearing their contents.
    //
    // Returns the number of cycle groups broken.
    size_t collect() {
        // Stop-The-World: pause all mutator threads before scanning roots.
        // If no threads are registered (single-threaded mode), safepoint is a no-op.
        bool stw_active = false;
        if (SafepointManager::instance().registered_thread_count() > 0) {
            try {
                SafepointManager::instance().request_safepoint(std::chrono::milliseconds(5000));
                stw_active = true;
            } catch (const std::runtime_error&) {
                // The registry lock cannot protect container writes by running mutators.
                return 0;
            }
        }

        struct ResumeGuard {
            bool active;
            ~ResumeGuard() {
                if (active) SafepointManager::instance().resume_mutators();
            }
        } resume{stw_active};
        std::lock_guard<std::mutex> lk(mutex_);

        stats_.total_collections++;
        stats_.roots_traced = roots_.size();

        // Step 1 & 2: traverse roots, collect reachable array/map raw pointers.
        std::unordered_set<const void*> reachable;
        for (const Value* root : roots_) {
            trace_value(*root, reachable);
        }

        // Trace dynamic roots from registered environments and stacks
        for (const auto& [_, scanner] : root_scanners_) {
            if (scanner) {
                scanner([this, &reachable](const Value& v) {
                    this->trace_value(v, reachable);
                });
            }
        }

        // Full collections must trace across ages. No write barrier is
        // required because a minor pass never breaks cycles or follows edges.
        promote(young_arrays_, tracked_arrays_);
        promote(young_maps_, tracked_maps_);

        // Step 3 & 4: find candidates not in reachable set and break them.
        size_t broken = 0;

        // Prune expired weak pointers and break unreachable cycles.
        {
            for (auto& wp : tracked_arrays_) {
                auto sp = wp.lock();
                if (!sp) {
                    // already freed — nothing to do
                    continue;
                }
                const void* raw = sp.get();
                if (reachable.count(raw) == 0) {
                    // Safety check: verify that this object actually contains a cyclic reference
                    // back to itself before clearing. This prevents data corruption of live
                    // objects held by C++ shared_ptrs that are not registered in GC roots.
                    std::unordered_set<const void*> visited;
                    bool is_cyclic = false;
                    for (const auto& elem : *sp) {
                        if (contains_target(elem, raw, visited)) {
                            is_cyclic = true;
                            break;
                        }
                    }
                    if (is_cyclic) {
                        sp->clear();
                        broken++;
                        stats_.objects_freed++;
                    }
                }
            }

            for (auto& wp : tracked_maps_) {
                auto sp = wp.lock();
                if (!sp) {
                    continue;
                }
                const void* raw = sp.get();
                if (reachable.count(raw) == 0) {
                    std::unordered_set<const void*> visited;
                    bool is_cyclic = false;
                    for (const auto& [k, v] : *sp) {
                        if (contains_target(v, raw, visited)) {
                            is_cyclic = true;
                            break;
                        }
                    }
                    if (is_cyclic) {
                        sp->clear();
                        broken++;
                        stats_.objects_freed++;
                    }
                }
            }
        }

        prune(tracked_arrays_, array_threshold_);
        prune(tracked_maps_, map_threshold_);
        stats_.cycles_broken += broken;
        return broken;
    }

    // Track a newly allocated array so the GC can inspect it for cycles.
    void track_array(const ArrayPtr& arr) {
        std::lock_guard<std::mutex> lk(mutex_);
        track(arr, young_arrays_, tracked_arrays_, array_threshold_);
    }

    // Track a newly allocated map.
    void track_map(const MapPtr& map) {
        std::lock_guard<std::mutex> lk(mutex_);
        track(map, young_maps_, tracked_maps_, map_threshold_);
    }

    // Return a copy of the current GC stats (thread-safe).
    GCStats stats() const {
        std::lock_guard<std::mutex> lk(mutex_);
        auto result = stats_;
        result.tracked_arrays = tracked_arrays_.size() + young_arrays_.size();
        result.tracked_maps = tracked_maps_.size() + young_maps_.size();
        return result;
    }

    // Reset stats counters (useful for testing).
    void reset_stats() {
        std::lock_guard<std::mutex> lk(mutex_);
        stats_ = {};
    }

private:
    // Expired weak references retain their control blocks until removed.
    // Prune only metadata here, never trace or mutate a live container.
    // The mature scan budget counts allocations even if no young objects survive.
    static constexpr size_t min_batch = 1024;
    size_t array_threshold_ = min_batch;
    size_t map_threshold_ = min_batch;

    template<class T>
    static void prune(std::vector<std::weak_ptr<T>>& entries, size_t& threshold) {
        std::erase_if(entries, [](const auto& entry) { return entry.expired(); });
        threshold = std::max(8 * min_batch, entries.size());
    }

    GCRegistry() = default;

    template<class T>
    static void promote(std::vector<std::weak_ptr<T>>& young,
                        std::vector<std::weak_ptr<T>>& mature) {
        for (auto& entry : young) {
            if (!entry.expired()) mature.push_back(std::move(entry));
        }
        young.clear();
    }

    template<class T>
    static void track(const std::shared_ptr<T>& object, std::vector<std::weak_ptr<T>>& young,
                      std::vector<std::weak_ptr<T>>& mature, size_t& threshold) {
        if (young.size() >= min_batch) {
            promote(young, mature);
            if (threshold <= min_batch) prune(mature, threshold);
            else threshold -= min_batch;
        }
        young.emplace_back(object);
    }

    // Checks if a Value contains an internal reference back to a target container (cycle detection)
    static bool contains_target(const Value& val, const void* target, std::unordered_set<const void*>& visited) {
        if (val.is_array()) {
            const void* ptr = val.as_array().get();
            if (ptr == target) return true;
            if (visited.insert(ptr).second) {
                for (const auto& elem : *val.as_array()) {
                    if (contains_target(elem, target, visited)) return true;
                }
            }
        } else if (val.is_map()) {
            const void* ptr = val.as_map().get();
            if (ptr == target) return true;
            if (visited.insert(ptr).second) {
                for (const auto& [k, v] : *val.as_map()) {
                    if (contains_target(v, target, visited)) return true;
                }
            }
        }
        return false;
    }

    // Recursively mark all arrays and maps reachable from a Value.
    void trace_value(const Value& val, std::unordered_set<const void*>& reachable) {
        if (val.is_array()) {
            const void* raw = val.as_array().get();
            if (reachable.insert(raw).second) {
                // newly seen — recurse into elements
                for (const Value& elem : *val.as_array()) {
                    trace_value(elem, reachable);
                }
            }
        } else if (val.is_map()) {
            const void* raw = val.as_map().get();
            if (reachable.insert(raw).second) {
                for (const auto& [k, v] : *val.as_map()) {
                    trace_value(v, reachable);
                }
            }
        }
        // Nil, bool, number, string, callable — no heap children to trace.
    }

    mutable std::mutex mutex_;
    std::unordered_set<const Value*> roots_;
    std::unordered_map<const void*, RootScanner> root_scanners_;
    std::vector<std::weak_ptr<std::vector<Value>>>                          tracked_arrays_;
    std::vector<std::weak_ptr<std::unordered_map<std::string, Value>>>      tracked_maps_;
    decltype(tracked_arrays_) young_arrays_;
    decltype(tracked_maps_) young_maps_;
    GCStats stats_;
};

// ----------------------------------------------------------------------------
// RAII helper: ScopedRoot
// Registers a Value as a GC root for the duration of its lifetime.
// Use this for stack-local Values that may contain arrays/maps.
//
// Example:
//   Value arr = make_array(...);
//   gc::ScopedRoot root(arr);
//   // ... arr is now a GC root and won't be broken ...
// ----------------------------------------------------------------------------
class ScopedRoot {
public:
    explicit ScopedRoot(const Value& val) : val_(&val) {
        GCRegistry::instance().add_root(val_);
    }
    ~ScopedRoot() {
        GCRegistry::instance().remove_root(val_);
    }

    ScopedRoot(const ScopedRoot&) = delete;
    ScopedRoot& operator=(const ScopedRoot&) = delete;

private:
    const Value* val_;
};

} // namespace gc
} // namespace raven
