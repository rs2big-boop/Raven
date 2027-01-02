#pragma once

#include "raven/concurrency/container_lock.hpp"
#include "raven/value.hpp"
#include <array>
#include <cmath>
#include <cstddef>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace raven::graphics::script_input {

// Copy only one array level under its existing stripe. Always release
// before interpreting children: an input can alias itself or a stripe.
inline std::vector<Value> bounded(const Value& value,std::size_t max,const char* shape){
    if(!value.is_array()||!value.as_array())throw std::runtime_error(shape);
    auto array=value.as_array();
    std::lock_guard lock(concurrency::ContainerLock::get_mutex(array.get()));
    if(array->size()>max)throw std::runtime_error(shape);
    return *array;
}

template<std::size_t N>
inline std::array<Value,N> fixed(const Value& value,const char* shape){
    if(!value.is_array()||!value.as_array())throw std::runtime_error(shape);
    auto array=value.as_array();
    std::lock_guard lock(concurrency::ContainerLock::get_mutex(array.get()));
    if(array->size()!=N)throw std::runtime_error(shape);
    std::array<Value,N> out{};
    for(std::size_t i=0;i<N;++i)out[i]=(*array)[i];
    return out;
}

// Numeric leaves need no Value copies or heap allocation.
template<std::size_t N>
inline std::array<double,N> components(const Value& value,const char* shape){
    if(!value.is_array()||!value.as_array())throw std::runtime_error(shape);
    auto array=value.as_array();
    std::lock_guard lock(concurrency::ContainerLock::get_mutex(array.get()));
    if(array->size()!=N)throw std::runtime_error(shape);
    std::array<double,N> out{};
    for(std::size_t i=0;i<N;++i){
        const auto& v=(*array)[i];
        if(!v.is_number()||!std::isfinite(v.as_number()))
            throw std::runtime_error("Graphics geometry expects finite numbers.");
        out[i]=v.as_number();
    }
    return out;
}

} // namespace raven::graphics::script_input
