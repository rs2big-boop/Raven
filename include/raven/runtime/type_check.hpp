#pragma once
#include <algorithm>
#include <cctype>
#include <mutex>
#include <string>
#include <vector>
#include "raven/value.hpp"
#include "raven/concurrency/container_lock.hpp"
#include "raven/runtime/memory/cycle_collector.hpp"

namespace raven {
// One type-check contract for the source interpreter, bytecode and native
// backend. Primitive aliases ignore case; user-defined names do not.
inline bool value_is_type(const Value& value,const std::string& type_name){
    std::string lower=type_name;
    for(char& c:lower)c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if(lower=="number"||lower=="num")return value.is_number();
    if(lower=="string"||lower=="str")return value.is_string();
    if(lower=="bool"||lower=="boolean")return value.is_bool();
    if(lower=="array"||lower=="list")return value.is_array();
    if(lower=="map"||lower=="dict")return value.is_map();
    if(lower=="nil"||lower=="null")return value.is_nil();
    if(lower=="function"||lower=="fn"||lower=="callable")return value.is_callable();
    if(!value.is_map()||!value.as_map())return false;

    Value name,supers;bool has_name=false;
    gc::ScopedRoots roots;roots.add(value);
    {
        const auto map=value.as_map();
        std::lock_guard lock(concurrency::ContainerLock::get_mutex(map.get()));
        const auto found=map->find("__type__");
        if(found!=map->end()){name=found->second;has_name=true;}
        const auto parents=map->find("__supers__");
        if(parents!=map->end())supers=parents->second;
    }
    roots.add(name);roots.add(supers);
    // Metadata need not be strings: retain historical display comparison
    // without formatting compound values while a container lock is held.
    if(has_name&&(name.is_string()?name.as_string()==type_name:name.to_string()==type_name))return true;
    if(!supers.is_array()||!supers.as_array())return false;
    std::vector<Value> snapshot;
    {
        const auto arr=supers.as_array();
        std::lock_guard lock(concurrency::ContainerLock::get_mutex(arr.get()));
        const auto first_complex=std::find_if(arr->begin(),arr->end(),[](const Value& v){return v.is_array()||v.is_map();});
        if(first_complex==arr->end()){
            for(const auto& parent:*arr)if(parent.is_string()?parent.as_string()==type_name:parent.to_string()==type_name)return true;
            return false;
        }
        snapshot=*arr;
    }
    // Values removed from the original metadata list by another mutator
    // still retain their graph while their display is inspected.
    gc::ScopedRoots snapshot_roots;
    for(const auto& parent:snapshot)snapshot_roots.add(parent);
    for(const auto& parent:snapshot)if(parent.is_string()?parent.as_string()==type_name:parent.to_string()==type_name)return true;
    return false;
}
} // namespace raven
