// Run under /usr/bin/time -v on Linux to measure maximum resident set size.
#include "raven/runtime/memory/cycle_collector.hpp"
#include <iostream>

int main() {
    using namespace raven;
    for (int i = 0; i < 500000; ++i) {
        Value array(std::make_shared<std::vector<Value>>());
        Value map(std::make_shared<std::unordered_map<std::string, Value>>());
    }
    const auto stats = gc::GCRegistry::instance().stats();
    std::cout << stats.tracked_arrays << " array entries, " << stats.tracked_maps
              << " map entries remaining before explicit collection\n";
}
