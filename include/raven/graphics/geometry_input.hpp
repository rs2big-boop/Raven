#pragma once

#include "raven/concurrency/container_lock.hpp"
#include "raven/value.hpp"
#include <array>
#include <cmath>
#include <cstddef>
#include <mutex>
#include <stdexcept>
#include <string>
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

// Small variable-arity UI records use stack storage, with shape and
// all fields captured under one stripe lock.
template<std::size_t N> struct Row {
    std::array<Value,N> values{};std::size_t count=0;
    const Value& operator[](std::size_t i)const{return values[i];}
    std::size_t size()const{return count;}
};
template<std::size_t N>
inline Row<N> bounded_row(const Value& value,std::size_t minimum,const char* shape){
    if(!value.is_array()||!value.as_array())throw std::runtime_error(shape);
    const auto array=value.as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(array.get()));
    if(array->size()<minimum||array->size()>N)throw std::runtime_error(shape);
    Row<N> out;out.count=array->size();for(std::size_t i=0;i<out.count;++i)out.values[i]=(*array)[i];
    return out;
}
// Capture only required map fields; optional tail entries retain presence
// separately from nil. Never copy unrelated user data from an input map.
template<std::size_t N> struct Fields {
    std::array<Value,N> values{};std::array<bool,N> present{};
    const Value& operator[](std::size_t i)const{return values[i];}
};
template<std::size_t N>
inline Fields<N> map_fields(const Value& value,const std::array<const char*,N>& keys,
                            std::size_t required,const char* shape,const char* missing_prefix){
    if(!value.is_map()||!value.as_map())throw std::runtime_error(shape);
    const auto map=value.as_map();std::lock_guard lock(concurrency::ContainerLock::get_mutex(map.get()));
    Fields<N> out;
    for(std::size_t i=0;i<N;++i){
        const auto found=map->find(keys[i]);
        if(found==map->end()){
            if(i<required)throw std::runtime_error(std::string(missing_prefix)+keys[i]);
        }else{out.values[i]=found->second;out.present[i]=true;}
    }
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
