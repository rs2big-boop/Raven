#pragma once
#include <algorithm>
#include <mutex>
#include <stdexcept>
#include <vector>
#include "raven/concurrency/container_lock.hpp"
#include "raven/value.hpp"

namespace raven {

// Snapshot the collection before iteration: appending to or removing from the
// original array/map must not invalidate the iterator or extend the loop.
// Map iteration is deterministic lexical key order on all platforms.
inline std::vector<Value> iteration_snapshot(const Value& collection) {
    if (collection.is_array()) {
        const auto& array = collection.as_array();
        std::lock_guard<std::mutex> lock(concurrency::ContainerLock::get_mutex(array.get()));
        return *array;
    }
    if (collection.is_map()) {
        const auto& map = collection.as_map();
        std::lock_guard<std::mutex> lock(concurrency::ContainerLock::get_mutex(map.get()));
        std::vector<std::string> keys;
        keys.reserve(map->size());
        for (const auto& entry : *map) keys.push_back(entry.first);
        std::sort(keys.begin(), keys.end());
        std::vector<Value> values;
        values.reserve(keys.size());
        for (auto& key : keys) values.emplace_back(std::move(key));
        return values;
    }
    throw std::runtime_error("Can only iterate over arrays or maps.");
}

} // namespace raven
