#pragma once
#include <algorithm>
#include <cmath>
#include <mutex>
#include <stdexcept>
#include <string>
#include "raven/concurrency/container_lock.hpp"
#include "raven/value.hpp"

namespace raven {

// The interpreter historically truncates fractional numeric indices toward
// zero. Keep that behavior, but never cast an out-of-range double to an integer.
inline long double finite_index(const Value& value, const char* error) {
    if (!value.is_number() || !std::isfinite(value.as_number())) throw std::runtime_error(error);
    return std::trunc(static_cast<long double>(value.as_number()));
}

inline size_t checked_index(const Value& value, size_t size, const char* error) {
    auto offset = finite_index(value, error);
    const auto length = static_cast<long double>(size);
    if (offset < 0) offset += length;
    if (offset < 0 || offset >= length) {
        throw std::runtime_error("Index out of bounds: " + value.to_string());
    }
    return static_cast<size_t>(offset);
}

inline size_t slice_bound(const Value& value, size_t size, const char* error) {
    auto offset = finite_index(value, error);
    const auto length = static_cast<long double>(size);
    if (offset < 0) offset += length;
    if (offset <= 0) return 0;
    if (offset >= length) return size;
    return static_cast<size_t>(offset);
}

// Destructuring is deliberately not strict indexing: missing values and
// sources of the wrong kind bind nil, strings split into bytes, and map
// methods are copied raw rather than bound to the original receiver.
inline Value destructure_array_element(const Value& obj,size_t index){
    if(obj.is_array()&&obj.as_array()){
        const auto& items=*obj.as_array();
        std::lock_guard lock(concurrency::ContainerLock::get_mutex(obj.as_array().get()));
        if(index<items.size())return items[index];
    }else if(obj.is_string()){
        const auto& text=obj.as_string();if(index<text.size())return Value(std::string(1,text[index]));
    }
    return Value();
}
inline Value destructure_map_element(const Value& obj,const std::string& name){
    if(obj.is_map()&&obj.as_map()){
        const auto& map=*obj.as_map();
        std::lock_guard lock(concurrency::ContainerLock::get_mutex(obj.as_map().get()));
        const auto it=map.find(name);if(it!=map.end())return it->second;
    }
    return Value();
}

// Declared by the interpreter runtime; property accesses bind receiver methods.
Value bind_if_method(const Value& receiver, const Value& property);

inline Value collection_property_get(const Value& obj, const Value& key, bool optional = false) {
    if (obj.is_map()) {
        const auto& map = *obj.as_map();
        Value property;
        // Compound key display may traverse the receiver or an aliased lock
        // stripe. Never format a key while holding the receiver lock.
        const auto converted=key.is_string()?std::string{}:key.to_string();
        const auto& name=key.is_string()?key.as_string():converted;
        {
            std::lock_guard<std::mutex> lock(concurrency::ContainerLock::get_mutex(obj.as_map().get()));
            const auto it = map.find(name);
            if (it == map.end()) return Value();
            property = it->second;
        }
        return bind_if_method(obj, property);
    }
    if (optional) return Value();
    throw std::runtime_error("Property access requires a map/object.");
}

inline Value collection_index_get(const Value& obj, const Value& key, bool optional = false) {
    if (obj.is_array()) {
        const auto& items = *obj.as_array();
        std::lock_guard<std::mutex> lock(concurrency::ContainerLock::get_mutex(obj.as_array().get()));
        return items[checked_index(key, items.size(), "Array index must be a finite number.")];
    }
    if (obj.is_map()) return collection_property_get(obj, key);
    if (obj.is_string()) {
        const auto& text = obj.as_string();
        return Value(std::string(1, text[checked_index(key, text.size(), "String index must be a finite number.")]));
    }
    if (optional) return Value();
    throw std::runtime_error("Only arrays, maps, and strings can be indexed.");
}

inline Value collection_index_set(const Value& obj, const Value& key, const Value& value, bool property_only = false) {
    if (!property_only && obj.is_array()) {
        auto& items = *obj.as_array();
        std::lock_guard<std::mutex> lock(concurrency::ContainerLock::get_mutex(obj.as_array().get()));
        items[checked_index(key, items.size(), "Array index must be a finite number.")] = value;
        return value;
    }
    if (obj.is_map()) {
        auto name=key.to_string();
        std::lock_guard<std::mutex> lock(concurrency::ContainerLock::get_mutex(obj.as_map().get()));
        (*obj.as_map())[std::move(name)] = value;
        return value;
    }
    if (property_only) throw std::runtime_error("Property assignment requires a map/object.");
    throw std::runtime_error("Only arrays and maps support index assignment.");
}

inline Value collection_slice(const Value& obj, const Value& start, const Value& end,
                              bool has_start, bool has_end) {
    auto bounds = [&](size_t size) {
        const auto first = has_start ? slice_bound(start, size, "Slice start index must be a finite number.") : 0;
        const auto last = has_end ? slice_bound(end, size, "Slice end index must be a finite number.") : size;
        return std::pair{first, std::max(first, last)};
    };
    if (obj.is_array()) {
        const auto& items = *obj.as_array();
        std::lock_guard<std::mutex> lock(concurrency::ContainerLock::get_mutex(obj.as_array().get()));
        const auto [first, last] = bounds(items.size());
        auto result = std::make_shared<std::vector<Value>>(items.begin() + first, items.begin() + last);
        return Value(std::move(result));
    }
    if (obj.is_string()) {
        const auto& text = obj.as_string();
        const auto [first, last] = bounds(text.size());
        return Value(text.substr(first, last - first));
    }
    throw std::runtime_error("Only arrays and strings can be sliced.");
}

} // namespace raven
