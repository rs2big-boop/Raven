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
#include <optional>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "raven/value.hpp"
#include "raven/environment.hpp"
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
    //   1. Walk every registered root with an explicit worklist.
    //   2. Record every unique ArrayPtr / MapPtr encountered.
    //   3. Among ALL known candidates (tracked via weak_ptr set), find those
    //      NOT reached from any root — those are cycle-only objects.
    //   4. Break cycles by clearing their contents.
    //
    // Returns the number of cycle groups broken.
    size_t collect() {
        // Always establish the safepoint barrier, even if no mutator is
        // registered yet: a new mutator may arrive during root scanning.
        try {
            SafepointManager::instance().request_safepoint(std::chrono::milliseconds(5000));
        } catch (const std::runtime_error&) {
            // The registry lock cannot protect container writes by running mutators.
            return 0;
        }

        struct ResumeGuard {
            ~ResumeGuard() {
                SafepointManager::instance().resume_mutators();
            }
        } resume;
        std::lock_guard<std::mutex> lk(mutex_);

        auto& automatic=automatic_collection();
        automatic.allocations=0;automatic.pending.store(false,std::memory_order_release);
        stats_.total_collections++;
        stats_.roots_traced = roots_.size();

        // Step 1 & 2: traverse roots, collect reachable array/map raw pointers.
        TraceState traced;
        auto& reachable = traced.containers;
        std::vector<Value> trace_pending;
        std::vector<const Value*> pending;
        std::vector<Value> candidate_owned;
        for (const Value* root : roots_) {
            trace_value(*root, traced, trace_pending);
        }

        // Trace dynamic roots from registered environments and stacks
        for (const auto& [_, scanner] : root_scanners_) {
            if (scanner) {
                scanner([this, &traced, &trace_pending](const Value& v) {
                    this->trace_value(v, traced, trace_pending);
                });
            }
        }

        // Full collections must trace across ages. No write barrier is
        // required because a minor pass never breaks cycles or follows edges.
        promote(young_arrays_, tracked_arrays_);
        promote(young_maps_, tracked_maps_);
        auto& cells=lexical_cells();
        promote(cells.young,cells.mature);
        auto& functions=lexical_functions();
        promote(functions.young,functions.mature);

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
                    CandidateState visited;
                    bool is_cyclic = false;
                    for (const auto& elem : *sp) {
                        if (walk_graph(elem, raw, traced, visited, pending, candidate_owned)) {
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
                    CandidateState visited;
                    bool is_cyclic = false;
                    for (const auto& [k, v] : *sp) {
                        if (walk_graph(v, raw, traced, visited, pending, candidate_owned)) {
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

        // A cycle can consist solely of a closure and captured lexical
        // cells, with no array/map candidate to break it. Only cells
        // explicitly registered at promotion can have their edge cleared.
        for(auto& wp:cells.mature){
            auto cell=wp.lock();
            if(!cell||traced.callables.count(cell.get()))continue;
            auto* slot=cell->gc_lexical_slot();
            if(!slot)continue;
            CandidateState visited;
            if(walk_graph(*slot,cell.get(),traced,visited,pending,candidate_owned)){
                *slot=Value();++broken;++stats_.objects_freed;
            }
        }
        // An AST closure can cycle solely through its lexical environment
        // (e.g. fn self(){return self;}). Only break the closure edge when
        // the function is unreachable AND an actual return path exists.
        for(auto& wp:functions.mature){
            auto fn=wp.lock();
            if(!fn||traced.callables.count(fn.get()))continue;
            const auto* env=fn->gc_lexical_environment();
            if(!env)continue;
            if(environment_reaches(*env,fn.get(),traced,pending,candidate_owned)&&fn->gc_break_lexical_environment()){
                ++broken;++stats_.objects_freed;
            }
        }
        prune(functions.mature,functions.threshold);
        prune(cells.mature,cells.threshold);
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

    // Called once, when an inline local is promoted to a shared cell.
    void track_lexical_cell(const std::shared_ptr<Callable>& cell){
        if(!cell||!cell->gc_lexical_slot())return;
        std::lock_guard<std::mutex> lk(mutex_);
        auto& cells=lexical_cells();track(cell,cells.young,cells.mature,cells.threshold);
    }
    size_t tracked_lexical_cells() const {
        std::lock_guard<std::mutex> lk(mutex_);
        const auto& cells=lexical_cells();return cells.young.size()+cells.mature.size();
    }

    void track_lexical_function(const std::shared_ptr<Callable>& fn){
        if(!fn||!fn->gc_lexical_environment())return;
        std::lock_guard<std::mutex> lk(mutex_);
        auto& functions=lexical_functions();track(fn,functions.young,functions.mature,functions.threshold);
    }
    size_t tracked_lexical_functions()const{
        std::lock_guard<std::mutex> lk(mutex_);
        const auto& f=lexical_functions();return f.young.size()+f.mature.size();
    }

    // Experimental opt-in cycle collection at registered language safepoints.
    // Allocating a Value never invokes GC while its destination is unrooted.
    struct AutomaticStats {bool enabled;std::size_t threshold,allocations;bool pending;};
    bool configure_automatic(bool enabled,std::size_t threshold){
        if(threshold<64||threshold>1000000)throw std::invalid_argument("Automatic GC threshold must be 64..1000000.");
        std::lock_guard lock(mutex_);
        auto& state=automatic_collection();const bool previous=state.enabled;
        state.enabled=enabled;state.threshold=threshold;state.allocations=0;
        state.pending.store(false,std::memory_order_release);return previous;
    }
    AutomaticStats automatic_stats()const{
        std::lock_guard lock(mutex_);const auto& s=automatic_collection();
        return {s.enabled,s.threshold,s.allocations,s.pending.load(std::memory_order_acquire)};
    }
    void maybe_collect(){
        auto& state=automatic_collection();
        if(!state.pending.load(std::memory_order_acquire))return;
        if(state.active.test_and_set(std::memory_order_acquire))return;
        struct Release{std::atomic_flag& flag;~Release(){flag.clear(std::memory_order_release);}} release{state.active};
        if(state.pending.exchange(false,std::memory_order_acq_rel))collect();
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
    struct AutomaticCollection{
        // The options and allocation counter are protected by mutex_.
        bool enabled=false;std::size_t threshold=4096,allocations=0;
        std::atomic<bool> pending{false};
        std::atomic_flag active=ATOMIC_FLAG_INIT;
    };
    static AutomaticCollection& automatic_collection(){static AutomaticCollection s;return s;}
    static void note_allocation_locked(){
        auto& s=automatic_collection();
        if(s.enabled&&++s.allocations>=s.threshold){
            s.allocations=0;s.pending.store(true,std::memory_order_release);
        }
    }
    static constexpr size_t min_batch = 1024;
    size_t array_threshold_ = min_batch;
    size_t map_threshold_ = min_batch;
    struct LexicalCells {
        std::vector<std::weak_ptr<Callable>> young,mature;
        size_t threshold=min_batch;
    };
    static LexicalCells& lexical_cells(){static LexicalCells cells;return cells;}
    static LexicalCells& lexical_functions(){static LexicalCells functions;return functions;}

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
        note_allocation_locked();
    }

    struct TraceState {
        std::unordered_set<const void*> containers;
        std::unordered_set<const Callable*> callables;
        std::unordered_set<const Environment*> environments;
    };

    struct CandidateEdges {
        std::unordered_set<const Callable*> callables;
        std::unordered_set<const Environment*> environments;
    };
    struct CandidateState {
        std::unordered_set<const void*> containers;
        std::optional<CandidateEdges> closure_edges;
    };

    // Find a return path to the candidate, including explicit callable
    // captures and lexical environments. Array/map edges in the stopped
    // graph can be borrowed; values received from a callable tracer or
    // environment snapshot must be owned until their traversal finishes.
    // Reachable nodes cannot lead back to an unreachable candidate. Pruning
    // them avoids rewalking global environments for every dead closure.
    static bool walk_graph(const Value& root,const void* target,const TraceState& reachable,
                           CandidateState& seen,std::vector<const Value*>& pending,
                           std::vector<Value>& owned) {
        const bool prune_containers=!reachable.containers.empty();
        bool found=false;
        const auto add_callable=[&](const Value& value){
            const auto fn=value.as_callable();
            if(!fn)return;
            if(fn.get()==target){found=true;return;}
            if(reachable.callables.count(fn.get()))return;
            if(!seen.closure_edges)seen.closure_edges.emplace();
            if(seen.closure_edges->callables.insert(fn.get()).second)owned.push_back(value);
        };
        const auto container_ptr=[](const Value& value)->const void*{
            if(value.is_array())return value.as_array().get();
            if(value.is_map())return value.as_map().get();
            return nullptr;
        };
        const auto enqueue_direct=[&](const Value& value){
            const void* ptr=container_ptr(value);
            if(!ptr){if(value.is_callable())add_callable(value);return found;}
            if(ptr==target)return true;
            if((!prune_containers||!reachable.containers.count(ptr))&&seen.containers.insert(ptr).second)
                pending.push_back(&value);
            return false;
        };
        const auto enqueue_owned=[&](const Value& value){
            const void* ptr=container_ptr(value);
            if(!ptr){if(value.is_callable())add_callable(value);return;}
            if(ptr==target){found=true;return;}
            if((!prune_containers||!reachable.containers.count(ptr))&&seen.containers.insert(ptr).second)
                owned.push_back(value);
        };
        const auto enqueue_env=[&](const Environment& env){
            if(!seen.closure_edges)seen.closure_edges.emplace();
            const Environment* current=&env;
            std::shared_ptr<Environment> parent;
            while(current&&!found&&!reachable.environments.count(current)&&seen.closure_edges->environments.insert(current).second){
                const auto snapshot=current->values();
                for(const auto& [_,value]:snapshot){enqueue_owned(value);if(found)break;}
                parent=current->enclosing();current=parent.get();
            }
        };
        if(enqueue_direct(root)){pending.clear();owned.clear();return true;}
        // Most candidate graphs only contain arrays/maps. Keep their
        // borrowed-pointer loop separate from capture traversal and avoid
        // owning copies or closure metadata on that path.
        while(!pending.empty()){
            const Value* current=pending.back();pending.pop_back();
            if(current->is_array()){
                for(const auto& elem:*current->as_array())if(enqueue_direct(elem)){
                    pending.clear();owned.clear();return true;
                }
            }else{
                for(const auto& [_,elem]:*current->as_map())if(enqueue_direct(elem)){
                    pending.clear();owned.clear();return true;
                }
            }
        }
        // Tracer callbacks and environment snapshots may yield ephemeral
        // Values. Take ownership along every edge in this second phase.
        while(!found&&!owned.empty()){
            Value current=std::move(owned.back());owned.pop_back();
            if(current.is_callable()){
                current.as_callable()->trace_gc_references(
                    [&](const Value& value){if(!found)enqueue_owned(value);},
                    [&](const Environment& env){if(!found)enqueue_env(env);});
            }else if(current.is_array()){
                for(const auto& elem:*current.as_array()){enqueue_owned(elem);if(found)break;}
            }else{
                for(const auto& [_,elem]:*current.as_map()){enqueue_owned(elem);if(found)break;}
            }
        }
        owned.clear();return found;
    }

    static bool environment_reaches(const Environment& root,const Callable* target,const TraceState& reachable,
                                    std::vector<const Value*>& pending,std::vector<Value>& owned){
        CandidateState seen;seen.closure_edges.emplace();
        const Environment* current=&root;
        std::shared_ptr<Environment> parent;
        while(current&&!reachable.environments.count(current)&&seen.closure_edges->environments.insert(current).second){
            const auto snapshot=current->values();
            for(const auto& [_,value]:snapshot)
                if(walk_graph(value,target,reachable,seen,pending,owned))return true;
            parent=current->enclosing();current=parent.get();
        }
        return false;
    }

    // Mark on enqueue. Keep owning Values in the reachability worklist:
    // callable tracers and environment snapshots may supply temporary Values.
    // Only container/callable references are copied, never scalar payloads.
    static void enqueue_trace(const Value& value, TraceState& traced, std::vector<Value>& pending) {
        bool first=false;
        if(value.is_array()){
            const auto* ptr=value.as_array().get();
            first=ptr && traced.containers.insert(ptr).second;
        }else if(value.is_map()){
            const auto* ptr=value.as_map().get();
            first=ptr && traced.containers.insert(ptr).second;
        }
        else if(value.is_callable()){
            const auto& fn=value.as_callable();
            first=fn && traced.callables.insert(fn.get()).second;
        }
        if(first)pending.push_back(value);
    }

    static void enqueue_environment(const Environment& environment, TraceState& traced,
                                    std::vector<Value>& pending) {
        const Environment* current=&environment;
        std::shared_ptr<Environment> parent;
        while(current && traced.environments.insert(current).second){
            const auto snapshot=current->values();
            for(const auto& [_,value]:snapshot)enqueue_trace(value,traced,pending);
            parent=current->enclosing();
            current=parent.get();
        }
    }

    // Mark live closures as well as arrays/maps without recursive graph
    // traversal. Drain before returning to a dynamic scanner.
    static void trace_value(const Value& root, TraceState& traced, std::vector<Value>& pending) {
        enqueue_trace(root,traced,pending);
        while(!pending.empty()){
            Value current=std::move(pending.back());pending.pop_back();
            if(current.is_array()){
                for(const auto& element:*current.as_array())enqueue_trace(element,traced,pending);
            }else if(current.is_map()){
                for(const auto& [_,value]:*current.as_map())enqueue_trace(value,traced,pending);
            }else{
                current.as_callable()->trace_gc_references(
                    [&traced,&pending](const Value& child){enqueue_trace(child,traced,pending);},
                    [&traced,&pending](const Environment& env){enqueue_environment(env,traced,pending);});
            }
        }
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

// Roots for a set of stable stack-local Values, e.g. a reserved argument
// vector. Add as each value is evaluated; the vector must not relocate.
class ScopedRoots {
public:
    ScopedRoots() = default;
    ~ScopedRoots() {
        for (const Value* value : values_) GCRegistry::instance().remove_root(value);
    }
    ScopedRoots(const ScopedRoots&) = delete;
    ScopedRoots& operator=(const ScopedRoots&) = delete;

    void add(const Value& value) {
        if (!value.is_array() && !value.is_map() && !value.is_callable()) return;
        values_.push_back(&value);
        try {
            GCRegistry::instance().add_root(&value);
        } catch (...) {
            values_.pop_back();
            throw;
        }
    }
private:
    std::vector<const Value*> values_;
};

} // namespace gc
} // namespace raven
