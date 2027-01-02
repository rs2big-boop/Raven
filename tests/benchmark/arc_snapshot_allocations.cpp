// Standalone microbenchmark for ArcRootRegistry, not the production GC:
// c++ -O3 -std=c++20 -pthread -Iinclude tests/benchmark/arc_snapshot_allocations.cpp -o arc_snapshot_bench
#include "raven/runtime/arc_root_registry.hpp"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <new>
#include <vector>

static thread_local bool measure_allocations = false;
static thread_local std::size_t allocations = 0, bytes = 0;
void* operator new(std::size_t n) {
    if (measure_allocations) { ++allocations; bytes += n; }
    if (auto* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

int main() {
    using Clock = std::chrono::steady_clock;
    auto& registry = raven::ArcRootRegistry::instance();
    for (bool skew : {false, true}) for (std::size_t count : {100u, 1000u, 10000u, 50000u}) {
        registry.clear();
        // 512-byte stride concentrates addresses in one 32-way stripe.
        std::vector<std::uint64_t> memory(count * (skew ? 64 : 1) + 64);
        std::vector<void*> expected;
        expected.reserve(count);
        for (std::size_t i = 0; i < count; ++i) {
            auto* p = &memory[i * (skew ? 64 : 1)];
            registry.register_root(p);
            expected.push_back(p);
        }
        auto sorted = expected;
        std::sort(sorted.begin(), sorted.end());
        for (bool reuse : {false, true}) {
            std::vector<void*> scratch;
            registry.snapshot_roots_into(scratch); // warm reusable capacity
            allocations = bytes = 0;
            measure_allocations = true;
            if (reuse) registry.snapshot_roots_into(scratch);
            else scratch = registry.snapshot_roots();
            measure_allocations = false;
            auto actual = scratch;
            std::sort(actual.begin(), actual.end());
            if (actual != sorted) return 1;
            const auto measured_allocs = allocations, measured_bytes = bytes;
            std::vector<double> times;
            const int loops = count >= 50000 ? 100 : count >= 10000 ? 200 : 1000;
            for (int sample = 0; sample < 8; ++sample) {
                const auto start = Clock::now();
                for (int n = 0; n < loops; ++n) {
                    if (reuse) registry.snapshot_roots_into(scratch);
                    else scratch = registry.snapshot_roots();
                    if (scratch.size() != count) return 2;
                }
                const double us = std::chrono::duration<double, std::micro>(Clock::now() - start).count() / loops;
                if (sample) times.push_back(us);
            }
            std::sort(times.begin(), times.end());
            std::cout << (skew ? "skew" : "spread") << " roots=" << count
                      << (reuse ? " reused" : " fresh") << " median_us=" << times[3]
                      << " allocations=" << measured_allocs << " allocated_bytes=" << measured_bytes << '\n';
        }
    }
    registry.clear();
}
