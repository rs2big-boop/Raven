#pragma once

#include "raven/concurrency/container_lock.hpp"
#include "raven/value.hpp"
#include "raven/environment.hpp"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cmath>
#include <mutex>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <unordered_set>

namespace raven::builtin {

// Common synchronous implementations: the interpreter, VM fast calls and
// native backend should have the same return values and argument errors.
// Hold the existing striped container lock while reading/mutating a shared
// mutable array/map; strings are immutable.
inline Value length(const Value& v) {
    if(v.is_string())return Value(static_cast<double>(v.as_string().size()));
    if(v.is_array()){
        std::lock_guard lock(concurrency::ContainerLock::get_mutex(v.as_array().get()));
        return Value(static_cast<double>(v.as_array()->size()));
    }
    if(v.is_map()){
        std::lock_guard lock(concurrency::ContainerLock::get_mutex(v.as_map().get()));
        return Value(static_cast<double>(v.as_map()->size()));
    }
    throw RuntimeError(Token{TokenType::Identifier,"len",0,0},"len() expects string, array, or map.");
}
inline Value array_push(const Value& arr,const Value& value){
    if(!arr.is_array())throw RuntimeError(Token{TokenType::Identifier,"push",0,0},"push() expects array as first argument.");
    std::lock_guard lock(concurrency::ContainerLock::get_mutex(arr.as_array().get()));
    arr.as_array()->push_back(value);return value;
}
inline Value array_pop(const Value& arr){
    if(!arr.is_array())throw RuntimeError(Token{TokenType::Identifier,"pop",0,0},"pop() expects array as argument.");
    std::lock_guard lock(concurrency::ContainerLock::get_mutex(arr.as_array().get()));
    auto& values=*arr.as_array();if(values.empty())return Value();
    Value result=values.back();values.pop_back();return result;
}
inline constexpr std::size_t max_bulk_array_elements=1000000;
inline std::size_t bulk_array_size(const Value& n,const char* name){
    if(!n.is_number()||!std::isfinite(n.as_number())||n.as_number()<0||
       n.as_number()>max_bulk_array_elements||std::trunc(n.as_number())!=n.as_number())
        throw RuntimeError(Token{TokenType::Identifier,name,0,0},"Array size must be an integer in 0..1000000.");
    return static_cast<std::size_t>(n.as_number());
}
inline void bounded_repeated_string(std::size_t count,const Value& value,const char* name){
    constexpr std::size_t max_bytes=64u*1024u*1024u;
    if(value.is_string()&&count&&value.as_string().size()>max_bytes/count)
        throw RuntimeError(Token{TokenType::Identifier,name,0,0},"Repeated string payload exceeds 64 MiB.");
}
inline Value array_filled(const Value& requested,const Value& value){
    const auto n=bulk_array_size(requested,"arr_filled");
    bounded_repeated_string(n,value,"arr_filled");
    return Value(std::make_shared<std::vector<Value>>(n,value));
}
inline Value array_resize(const Value& arr,const Value& requested,const Value& value){
    if(!arr.is_array()||!arr.as_array())
        throw RuntimeError(Token{TokenType::Identifier,"arr_resize",0,0},"arr_resize() expects an array.");
    const auto n=bulk_array_size(requested,"arr_resize");
    auto ptr=arr.as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(ptr.get()));
    if(n<=ptr->size())ptr->resize(n);
    else{
        bounded_repeated_string(n-ptr->size(),value,"arr_resize");
        const Value stable=value; // preserve a fill value that aliases an existing slot
        ptr->resize(n,stable);
    }
    return Value(static_cast<double>(n));
}
// Copy an existing bounded range in place. Scalar-only sources can use
// overlap-safe assignment without allocating a temporary, while general
// Values are snapshotted before any destination slot is modified.
inline Value array_copy_into(const Value& destination,const Value& destination_start,
                             const Value& source,const Value& source_start,const Value& count){
    constexpr auto name="arr_copy_into";
    if(!destination.is_array()||!destination.as_array()||!source.is_array()||!source.as_array())
        throw RuntimeError(Token{TokenType::Identifier,name,0,0},"arr_copy_into() expects two arrays.");
    const auto di=bulk_array_size(destination_start,name),si=bulk_array_size(source_start,name),n=bulk_array_size(count,name);
    const auto dst=destination.as_array(),src=source.as_array();
    const auto copy=[&]{
        if(di>dst->size()||si>src->size()||n>dst->size()-di||n>src->size()-si)
            throw RuntimeError(Token{TokenType::Identifier,name,0,0},"Copy range is outside the array.");
        if(!n||(dst.get()==src.get()&&di==si))return Value(static_cast<double>(n));
        bool scalar=true;std::size_t bytes=0;constexpr std::size_t max_bytes=64u*1024u*1024u;
        for(std::size_t i=0;i<n;++i){
            const auto& v=(*src)[si+i];
            scalar=scalar&&(v.is_nil()||v.is_number()||v.is_bool());
            if(v.is_string()){
                if(v.as_string().size()>max_bytes-bytes)
                    throw RuntimeError(Token{TokenType::Identifier,name,0,0},"Copy string payload exceeds 64 MiB.");
                bytes+=v.as_string().size();
            }
        }
        if(scalar){
            if(dst.get()==src.get()&&di>si&&di-si<n)
                for(std::size_t i=n;i-->0;)(*dst)[di+i]=(*src)[si+i];
            else for(std::size_t i=0;i<n;++i)(*dst)[di+i]=(*src)[si+i];
        }else{
            std::vector<Value> snapshot(src->begin()+si,src->begin()+si+n);
            static_assert(std::is_nothrow_move_assignable_v<Value>);
            for(std::size_t i=0;i<n;++i)(*dst)[di+i]=std::move(snapshot[i]);
        }
        return Value(static_cast<double>(n));
    };
    auto& dl=concurrency::ContainerLock::get_mutex(dst.get());auto& sl=concurrency::ContainerLock::get_mutex(src.get());
    if(&dl==&sl){std::lock_guard lock(dl);return copy();}
    std::scoped_lock lock(dl,sl);return copy();
}
// Fill existing slots without changing capacity or identity. For values
// requiring a potentially throwing copy, materialize all copies first.
inline Value array_fill_range(const Value& arr,const Value& start,const Value& count,const Value& value){
    constexpr auto name="arr_fill_range";
    if(!arr.is_array()||!arr.as_array())
        throw RuntimeError(Token{TokenType::Identifier,name,0,0},"arr_fill_range() expects an array.");
    const auto pos=bulk_array_size(start,name),n=bulk_array_size(count,name);
    auto ptr=arr.as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(ptr.get()));
    if(pos>ptr->size()||n>ptr->size()-pos)
        throw RuntimeError(Token{TokenType::Identifier,name,0,0},"Fill range is outside the array.");
    if(!n)return Value(0.);
    bounded_repeated_string(n,value,name);
    const Value stable=value;
    if(stable.is_nil()||stable.is_number()||stable.is_bool()){
        std::fill_n(ptr->begin()+pos,n,stable);
    }else{
        std::vector<Value> snapshot(n,stable);
        static_assert(std::is_nothrow_move_assignable_v<Value>);
        for(std::size_t i=0;i<n;++i)(*ptr)[pos+i]=std::move(snapshot[i]);
    }
    return Value(static_cast<double>(n));
}
// Replace a range and return its removed shallow values. All allocations
// and potentially throwing copies happen before mutation of destination slots.
inline Value array_splice(const Value& arr,const Value& start,const Value& count,const Value& replacement){
    constexpr auto name="arr_splice";
    if(!arr.is_array()||!arr.as_array()||!replacement.is_array()||!replacement.as_array())
        throw RuntimeError(Token{TokenType::Identifier,name,0,0},"arr_splice() expects an array and an array of replacements.");
    const auto pos=bulk_array_size(start,name),n=bulk_array_size(count,name);
    const auto dst=arr.as_array(),src=replacement.as_array();
    std::shared_ptr<std::vector<Value>> removed;
    const auto splice=[&]{
        if(pos>dst->size()||n>dst->size()-pos)
            throw RuntimeError(Token{TokenType::Identifier,name,0,0},"Splice range is outside the array.");
        const auto keep=dst->size()-n;
        if(keep>max_bulk_array_elements||src->size()>max_bulk_array_elements-keep)
            throw RuntimeError(Token{TokenType::Identifier,name,0,0},"Splice result exceeds one million elements.");
        constexpr std::size_t max_bytes=64u*1024u*1024u;std::size_t bytes=0;
        const auto account=[&](const Value& v){
            if(v.is_string()){
                if(v.as_string().size()>max_bytes-bytes)
                    throw RuntimeError(Token{TokenType::Identifier,name,0,0},"Splice copied string payload exceeds 64 MiB.");
                bytes+=v.as_string().size();
            }
        };
        for(std::size_t i=0;i<n;++i)account((*dst)[pos+i]);
        for(const auto& v:*src)account(v);
        removed=std::make_shared<std::vector<Value>>(dst->begin()+pos,dst->begin()+pos+n);
        if(!n&&src->empty())return;
        std::vector<Value> values(src->begin(),src->end());
        const auto final_size=keep+values.size();
        if(final_size>dst->capacity()){
            const auto doubled=std::min(max_bulk_array_elements,dst->capacity()*2);
            dst->reserve(std::max(final_size,doubled));
        }
        static_assert(std::is_nothrow_move_constructible_v<Value>&&std::is_nothrow_move_assignable_v<Value>);
        if(n==values.size()){
            // Equal-size replacement needs no shifting.
            for(std::size_t i=0;i<n;++i)(*dst)[pos+i]=std::move(values[i]);
        }else{
            // Shift the surviving tail exactly once rather than erase+insert.
            const auto previous=dst->size(),tail=pos+n;
            if(final_size>previous){
                dst->resize(final_size);
                std::move_backward(dst->begin()+tail,dst->begin()+previous,dst->end());
            }else{
                std::move(dst->begin()+tail,dst->end(),dst->begin()+pos+values.size());
                dst->resize(final_size);
            }
            for(std::size_t i=0;i<values.size();++i)(*dst)[pos+i]=std::move(values[i]);
        }
    };
    auto& dl=concurrency::ContainerLock::get_mutex(dst.get());auto& sl=concurrency::ContainerLock::get_mutex(src.get());
    if(&dl==&sl){std::lock_guard lock(dl);splice();}else{std::scoped_lock lock(dl,sl);splice();}
    // Register the returned container only after releasing the array locks.
    return Value(std::move(removed));
}
// Index validation precedes every mutation; moves preserve nested identity.
inline Value array_swap(const Value& arr,const Value& first,const Value& second){
    constexpr auto name="arr_swap";
    if(!arr.is_array()||!arr.as_array())
        throw RuntimeError(Token{TokenType::Identifier,name,0,0},"arr_swap() expects an array.");
    const auto i=bulk_array_size(first,name),j=bulk_array_size(second,name);
    auto ptr=arr.as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(ptr.get()));
    if(i>=ptr->size()||j>=ptr->size())
        throw RuntimeError(Token{TokenType::Identifier,name,0,0},"Swap index is outside the array.");
    if(i==j)return Value(false);
    static_assert(std::is_nothrow_swappable_v<Value>);
    std::swap((*ptr)[i],(*ptr)[j]);return Value(true);
}
inline Value array_swap_remove(const Value& arr,const Value& index){
    constexpr auto name="arr_swap_remove";
    if(!arr.is_array()||!arr.as_array())
        throw RuntimeError(Token{TokenType::Identifier,name,0,0},"arr_swap_remove() expects an array.");
    const auto i=bulk_array_size(index,name);
    auto ptr=arr.as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(ptr.get()));
    if(i>=ptr->size())throw RuntimeError(Token{TokenType::Identifier,name,0,0},"Remove index is outside the array.");
    static_assert(std::is_nothrow_move_constructible_v<Value>&&std::is_nothrow_move_assignable_v<Value>);
    Value removed=std::move((*ptr)[i]);
    if(i+1!=ptr->size())(*ptr)[i]=std::move(ptr->back());
    ptr->pop_back();return removed;
}
// Search sorted homogeneous arrays in O(log n) under one coherent lock.
inline Value array_search_bounds(const Value& arr,const Value& key,const Value& mode){
    const auto error=[](const char* message){return RuntimeError(Token{TokenType::Identifier,"arr_search_bounds",0,0},message);};
    if(!arr.is_array()||!arr.as_array())throw error("Binary search expects an array");
    const bool numeric=key.is_number();
    if((!numeric&&!key.is_string())||(numeric&&!std::isfinite(key.as_number())))
        throw error("Binary search key must be a finite number or string");
    if(!mode.is_string())throw error("Binary search mode must be lower, upper, first or range");
    const auto& kind=mode.as_string();
    if(kind!="lower"&&kind!="upper"&&kind!="first"&&kind!="range")
        throw error("Binary search mode must be lower, upper, first or range");
    std::size_t lo=0,hi=0;bool found=false;
    const auto data=arr.as_array();
    {
        std::lock_guard lock(concurrency::ContainerLock::get_mutex(data.get()));
        const auto compare=[&](const Value& v){
            if(numeric){
                if(!v.is_number()||!std::isfinite(v.as_number()))throw error("Binary search requires homogeneous finite keys");
                const double x=v.as_number(),y=key.as_number();return x<y?-1:x>y?1:0;
            }
            if(!v.is_string())throw error("Binary search requires homogeneous finite keys");
            const auto& x=v.as_string();const auto& y=key.as_string();return x<y?-1:x>y?1:0;
        };
        const auto bound=[&](bool upper){
            std::size_t low=0,high=data->size();
            while(low<high){
                const auto mid=low+(high-low)/2;const auto cmp=compare((*data)[mid]);
                if(cmp<0||(upper&&cmp==0))low=mid+1;else high=mid;
            }
            return low;
        };
        if(kind!="upper")lo=bound(false);
        if(kind=="upper"||kind=="range")hi=bound(true);
        if(kind=="first"&&lo<data->size())found=compare((*data)[lo])==0;
    }
    if(kind=="range")return Value(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{Value(static_cast<double>(lo)),Value(static_cast<double>(hi))}));
    if(kind=="first"&&!found)return Value(-1.);
    return Value(static_cast<double>(kind=="upper"?hi:lo));
}
// In-place range permutations hold one lock and never copy or allocate Values.
inline Value array_reverse_range(const Value& arr,const Value& start,const Value& count){
    constexpr auto name="arr_reverse_range";
    if(!arr.is_array()||!arr.as_array())
        throw RuntimeError(Token{TokenType::Identifier,name,0,0},"arr_reverse_range() expects an array.");
    const auto pos=bulk_array_size(start,name),n=bulk_array_size(count,name);
    const auto ptr=arr.as_array();
    std::lock_guard lock(concurrency::ContainerLock::get_mutex(ptr.get()));
    if(pos>ptr->size()||n>ptr->size()-pos)
        throw RuntimeError(Token{TokenType::Identifier,name,0,0},"Reverse range is outside the array.");
    if(n<2)return Value(false);
    static_assert(std::is_nothrow_swappable_v<Value>);
    std::reverse(ptr->begin()+pos,ptr->begin()+pos+n);
    return Value(true);
}
inline Value array_rotate_range(const Value& arr,const Value& start,const Value& count,const Value& shift){
    constexpr auto name="arr_rotate_range";
    if(!arr.is_array()||!arr.as_array())
        throw RuntimeError(Token{TokenType::Identifier,name,0,0},"arr_rotate_range() expects an array.");
    const auto pos=bulk_array_size(start,name),n=bulk_array_size(count,name);
    if(!shift.is_number()||!std::isfinite(shift.as_number())||
       std::abs(shift.as_number())>max_bulk_array_elements||std::trunc(shift.as_number())!=shift.as_number())
        throw RuntimeError(Token{TokenType::Identifier,name,0,0},"Rotation shift must be an integer in -1000000..1000000.");
    const auto ptr=arr.as_array();
    std::lock_guard lock(concurrency::ContainerLock::get_mutex(ptr.get()));
    if(pos>ptr->size()||n>ptr->size()-pos)
        throw RuntimeError(Token{TokenType::Identifier,name,0,0},"Rotate range is outside the array.");
    if(n<2)return Value(false);
    auto right=static_cast<std::int64_t>(shift.as_number())%static_cast<std::int64_t>(n);
    if(right<0)right+=static_cast<std::int64_t>(n);
    if(!right)return Value(false);
    static_assert(std::is_nothrow_swappable_v<Value>&&std::is_nothrow_move_constructible_v<Value>&&std::is_nothrow_move_assignable_v<Value>);
    auto first=ptr->begin()+pos,last=first+n;
    std::rotate(first,last-right,last);
    return Value(true);
}
inline Value array_capacity(const Value& arr){
    if(!arr.is_array()||!arr.as_array())throw RuntimeError(Token{TokenType::Identifier,"arr_capacity",0,0},"arr_capacity() expects an array.");
    auto ptr=arr.as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(ptr.get()));
    return Value(static_cast<double>(ptr->capacity()));
}
inline Value array_reserve(const Value& arr,const Value& requested){
    if(!arr.is_array()||!arr.as_array()||!requested.is_number()||!std::isfinite(requested.as_number())||
       requested.as_number()<0||requested.as_number()>max_bulk_array_elements||std::trunc(requested.as_number())!=requested.as_number())
        throw RuntimeError(Token{TokenType::Identifier,"arr_reserve",0,0},"arr_reserve() expects array and integer capacity 0..1000000.");
    auto ptr=arr.as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(ptr.get()));
    ptr->reserve(static_cast<std::size_t>(requested.as_number()));return Value(static_cast<double>(ptr->capacity()));
}
// Ordered shallow concatenation from one pair of container snapshots.
// Reserve exactly once; release source locks before registering the result.
inline Value array_concat(const Value& left,const Value& right){
    if(!left.is_array()||!right.is_array()||!left.as_array()||!right.as_array())
        throw RuntimeError(Token{TokenType::Plus,"+",0,0},"Array concatenation expects two arrays.");
    const auto a=left.as_array(),b=right.as_array();
    auto out=std::make_shared<std::vector<Value>>();
    auto& al=concurrency::ContainerLock::get_mutex(a.get());auto& bl=concurrency::ContainerLock::get_mutex(b.get());
    const auto copy=[&]{
        if(b->size()>out->max_size()-a->size())throw std::length_error("Concatenated array exceeds representable size.");
        out->reserve(a->size()+b->size());
        out->insert(out->end(),a->begin(),a->end());out->insert(out->end(),b->begin(),b->end());
    };
    if(&al==&bl){std::lock_guard lock(al);copy();}
    else{std::scoped_lock lock(al,bl);copy();}
    return Value(std::move(out));
}
// Literal spreads append shallow entries under one coherent source/target
// lock pair. Unlike the bounded arr_extend API, retain ordinary literal
// capacity semantics (up to representable vector size).
inline void array_literal_spread(const Value& target,const Value& item){
    if(!target.is_array()||!target.as_array()||!item.is_array()||!item.as_array())
        throw std::runtime_error("Invalid array spread.");
    const auto dst=target.as_array(),src=item.as_array();
    auto& dl=concurrency::ContainerLock::get_mutex(dst.get());auto& sl=concurrency::ContainerLock::get_mutex(src.get());
    const auto append=[&]{
        const auto n=src->size(),old=dst->size();
        if(n>dst->max_size()-old)throw std::length_error("Array spread exceeds representable size.");
        if(dst.get()==src.get()){
            // Reserve before self-copy so original slots cannot relocate.
            dst->reserve(old+n);
            for(std::size_t i=0;i<n;++i)dst->push_back((*src)[i]);
        }else dst->insert(dst->end(),src->begin(),src->end());
    };
    if(&dl==&sl){std::lock_guard lock(dl);append();}
    else{std::scoped_lock lock(dl,sl);append();}
}
inline void map_literal_spread(const Value& target,const Value& item){
    if(!item.is_map())return; // legacy non-map spreads are ignored
    if(!target.is_map()||!target.as_map()||!item.as_map())throw std::runtime_error("Invalid map spread.");
    const auto dst=target.as_map(),src=item.as_map();if(dst==src)return;
    auto& dl=concurrency::ContainerLock::get_mutex(dst.get());auto& sl=concurrency::ContainerLock::get_mutex(src.get());
    const auto append=[&]{for(const auto& [key,value]:*src)dst->insert_or_assign(key,value);};
    if(&dl==&sl){std::lock_guard lock(dl);append();}
    else{std::scoped_lock lock(dl,sl);append();}
}
inline Value array_extend(const Value& arr,const Value& source){
    if(!arr.is_array()||!arr.as_array()||!source.is_array()||!source.as_array())
        throw RuntimeError(Token{TokenType::Identifier,"arr_extend",0,0},"arr_extend() expects two arrays.");
    auto dst=arr.as_array(),src=source.as_array();auto& dm=concurrency::ContainerLock::get_mutex(dst.get());auto& sm=concurrency::ContainerLock::get_mutex(src.get());
    const auto append=[&]{
        const auto old=dst->size(),n=src->size();if(!n)return Value(static_cast<double>(old));
        if(old>max_bulk_array_elements||n>max_bulk_array_elements-old)
            throw RuntimeError(Token{TokenType::Identifier,"arr_extend",0,0},"arr_extend() exceeds one million elements.");
        const auto total=old+n;
        // Preserve geometric growth for repeated small extends. Reserve
        // before copying, so even self-extension keeps its source valid.
        if(total>dst->capacity()){
            const auto doubled=std::min(max_bulk_array_elements,dst->capacity()*2);
            dst->reserve(std::max(total,doubled));
        }
        try{for(std::size_t i=0;i<n;++i)dst->push_back((*src)[i]);}
        catch(...){dst->resize(old);throw;}
        return Value(static_cast<double>(dst->size()));
    };
    // Striped locks may alias even for distinct arrays; never lock a
    // nonrecursive mutex twice. Otherwise lock in a deadlock-safe pair.
    if(&dm==&sm){std::lock_guard lock(dm);return append();}
    std::scoped_lock locks(dm,sm);return append();
}
// Numbers precede all other values; NaNs are last within the numeric
// category. This is a strict weak order even for mixed types and NaN.
inline bool sort_number_less(double a,double b){
    return !std::isnan(a)&&(std::isnan(b)||a<b);
}
// Compare the top-level slot, not recursive structural equality, while
// checking for concurrent modification before committing a sorted snapshot.
inline bool same_slot(const Value& a,const Value& b){
    if(a.is_number())return b.is_number()&&std::bit_cast<std::uint64_t>(a.as_number())==std::bit_cast<std::uint64_t>(b.as_number());
    if(a.is_nil())return b.is_nil();
    if(a.is_bool())return b.is_bool()&&a.as_bool()==b.as_bool();
    if(a.is_string())return b.is_string()&&a.as_string()==b.as_string();
    if(a.is_array())return b.is_array()&&a.as_array()==b.as_array();
    if(a.is_map())return b.is_map()&&a.as_map()==b.as_map();
    if(a.is_callable())return b.is_callable()&&a.as_callable()==b.as_callable();
    return a.is_moved()&&b.is_moved()&&a.as_moved().var_name==b.as_moved().var_name;
}
// Validated finite numeric or immutable string keys. Original index
// provides stability in both directions without a callback in the comparator.
struct SortKeyEntry {Value key;std::size_t index;};
inline void order_sort_keys(std::vector<SortKeyEntry>& entries,bool descending){
    const auto compare=[](const Value& a,const Value& b){
        if(a.is_number()!=b.is_number())return a.is_number()?-1:1;
        if(a.is_number()){const double x=a.as_number(),y=b.as_number();return x<y?-1:x>y?1:0;}
        const auto& x=a.as_string();const auto& y=b.as_string();return x<y?-1:x>y?1:0;
    };
    std::sort(entries.begin(),entries.end(),[&](const SortKeyEntry& a,const SortKeyEntry& b){
        const int order=compare(a.key,b.key);
        return order?(descending?order>0:order<0):a.index<b.index;
    });
}
inline Value array_sort(const Value& arr){
    if(!arr.is_array()||!arr.as_array())throw RuntimeError(Token{TokenType::Identifier,"sort_arr",0,0},"sort_arr() expects an array.");
    auto data=arr.as_array();auto& lock=concurrency::ContainerLock::get_mutex(data.get());
    std::vector<Value> snapshot;
    {
        std::lock_guard guard(lock);
        if(data->size()<2)return arr;
        if(std::all_of(data->begin(),data->end(),[](const Value& v){return v.is_number();})){
            std::sort(data->begin(),data->end(),[](const Value& a,const Value& b){return sort_number_less(a.as_number(),b.as_number());});
            return arr;
        }
        if(std::all_of(data->begin(),data->end(),[](const Value& v){return v.is_string();})){
            std::sort(data->begin(),data->end(),[](const Value& a,const Value& b){return a.as_string()<b.as_string();});
            return arr;
        }
        snapshot=*data;
    }
    struct Key {std::size_t index;std::string text;};
    std::vector<Key> keys;keys.reserve(snapshot.size());
    std::size_t key_bytes=0;constexpr std::size_t max_key_bytes=64u*1024u*1024u;
    for(std::size_t i=0;i<snapshot.size();++i){
        const auto& v=snapshot[i];auto text=v.is_number()?std::string{}:v.to_string();
        if(text.size()>max_key_bytes-key_bytes)throw RuntimeError(Token{TokenType::Identifier,"sort_arr",0,0},"sort_arr() display keys exceed 64 MiB.");
        key_bytes+=text.size();keys.push_back({i,std::move(text)});
    }
    std::sort(keys.begin(),keys.end(),[&](const Key& a,const Key& b){
        const auto& x=snapshot[a.index];const auto& y=snapshot[b.index];
        if(x.is_number()!=y.is_number())return x.is_number();
        if(x.is_number()){
            if(sort_number_less(x.as_number(),y.as_number()))return true;
            if(sort_number_less(y.as_number(),x.as_number()))return false;
        }else if(a.text!=b.text)return a.text<b.text;
        return a.index<b.index; // stable ties, with one formatting pass
    });
    {
        std::lock_guard guard(lock);
        if(data->size()!=snapshot.size()||!std::equal(data->begin(),data->end(),snapshot.begin(),same_slot))
            throw RuntimeError(Token{TokenType::Identifier,"sort_arr",0,0},"sort_arr() array changed during sort.");
        for(std::size_t i=0;i<keys.size();++i)(*data)[i]=std::move(snapshot[keys[i].index]);
    }
    return arr;
}
// Stable shallow uniqueness uses language equality, never display strings.
inline Value array_unique(const Value& arr){
    if(!arr.is_array()||!arr.as_array())throw RuntimeError(Token{TokenType::Identifier,"arr_unique",0,0},"arr_unique() expects an array.");
    std::vector<Value> snapshot;
    {auto ptr=arr.as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(ptr.get()));
     if(ptr->size()>max_bulk_array_elements)throw RuntimeError(Token{TokenType::Identifier,"arr_unique",0,0},"arr_unique() exceeds one million elements.");
     snapshot=*ptr;}
    auto result=std::make_shared<std::vector<Value>>();
    result->reserve(std::min<std::size_t>(snapshot.size(),1024));
    std::unordered_set<double> numbers;
    // Views refer to the immutable snapshot, which is not moved or resized.
    std::unordered_set<std::string_view> strings;
    std::vector<std::size_t> arrays,maps;
    bool nil=false,booleans[2]={false,false};
    std::size_t comparisons=0;constexpr std::size_t max_comparisons=4000000;
    for(const auto& v:snapshot){
        bool fresh=true;
        if(v.is_nil()){fresh=!nil;nil=true;}
        else if(v.is_bool()){auto& flag=booleans[v.as_bool()?1:0];fresh=!flag;flag=true;}
        else if(v.is_number()){const double n=v.as_number();if(!std::isnan(n))fresh=numbers.insert(n).second;}
        else if(v.is_string())fresh=strings.insert(v.as_string()).second;
        else if(v.is_array()||v.is_map()){
            auto& prior=v.is_array()?arrays:maps;
            for(auto index:prior){
                if(++comparisons>max_comparisons)throw RuntimeError(Token{TokenType::Identifier,"arr_unique",0,0},"arr_unique() structural comparison budget exceeded.");
                if((*result)[index]==v){fresh=false;break;}
            }
            if(fresh)prior.push_back(result->size());
        }
        // Callable, moved and NaN values do not compare equal in Raven.
        if(fresh)result->push_back(v);
    }
    return Value(std::move(result));
}
inline Value array_reverse(const Value& arr){
    if(!arr.is_array())return arr;
    std::lock_guard lock(concurrency::ContainerLock::get_mutex(arr.as_array().get()));
    const auto& values=*arr.as_array();
    return Value(std::make_shared<std::vector<Value>>(values.rbegin(),values.rend()));
}
// Copy a custom string hook under the map lock. Never run user code while
// a container stripe is held; another mutator may replace the hook afterward.
inline Value map_string_hook(const Value& value){
    if(!value.is_map()||!value.as_map())return Value();
    const auto map=value.as_map();
    std::lock_guard lock(concurrency::ContainerLock::get_mutex(map.get()));
    auto it=map->find("toString");
    if(it==map->end())it=map->find("to_string");
    return it!=map->end()&&it->second.is_callable()?it->second:Value();
}
inline Value map_keys(const Value& map){
    if(!map.is_map())throw RuntimeError(Token{TokenType::Identifier,"keys",0,0},"keys() expects map as argument.");
    std::lock_guard lock(concurrency::ContainerLock::get_mutex(map.as_map().get()));
    const auto& data=*map.as_map();auto result=std::make_shared<std::vector<Value>>();result->reserve(data.size());
    for(const auto& [key,_]:data)result->emplace_back(key);
    return Value(std::move(result));
}
inline Value map_values(const Value& map){
    if(!map.is_map())throw RuntimeError(Token{TokenType::Identifier,"values",0,0},"values() expects map as argument.");
    std::lock_guard lock(concurrency::ContainerLock::get_mutex(map.as_map().get()));
    const auto& data=*map.as_map();auto result=std::make_shared<std::vector<Value>>();result->reserve(data.size());
    for(const auto& [_,value]:data)result->push_back(value);
    return Value(std::move(result));
}
// Merge is a shallow snapshot. Both maps remain unchanged; the right map
// wins duplicate keys. Lock stripes exactly once even under address aliasing.
inline Value map_merge(const Value& left,const Value& right){
    using Map=std::unordered_map<std::string,Value>;
    auto l=left.is_map()?left.as_map():nullptr;
    auto r=right.is_map()?right.as_map():nullptr;
    auto result=std::make_shared<Map>();
    if(l&&r){
        auto& lm=concurrency::ContainerLock::get_mutex(l.get());
        auto& rm=concurrency::ContainerLock::get_mutex(r.get());
        const auto copy=[&]{
            *result=*l;
            if(l!=r)for(const auto& [key,value]:*r)result->insert_or_assign(key,value);
        };
        if(&lm==&rm){std::lock_guard lock(lm);copy();}
        else {std::scoped_lock locks(lm,rm);copy();}
    }else if(auto source=l?l:r){
        std::lock_guard lock(concurrency::ContainerLock::get_mutex(source.get()));*result=*source;
    }
    return Value(std::move(result));
}
inline Value map_delete(const Value& map,const Value& key){
    if(!map.is_map())return map;
    // Never format a potentially compound key while holding its map lock.
    const auto text=key.to_string();auto data=map.as_map();
    std::lock_guard lock(concurrency::ContainerLock::get_mutex(data.get()));data->erase(text);
    return map;
}
inline Value map_contains(const Value& map,const Value& key){
    if(!map.is_map())return Value(false);
    if(key.is_string()){
        std::lock_guard lock(concurrency::ContainerLock::get_mutex(map.as_map().get()));
        return Value(map.as_map()->count(key.as_string())>0);
    }
    // Format before locking: formatting a compound key may traverse other
    // objects and should not extend this critical section.
    const auto text=key.to_string();
    std::lock_guard lock(concurrency::ContainerLock::get_mutex(map.as_map().get()));
    return Value(map.as_map()->count(text)>0);
}

// Search the outer sequence coherently; comparing nested containers may
// acquire other stripes, so release the outer lock before structural
// comparisons. Primitive searches need no snapshot or allocation.
inline double sequence_index(const Value& haystack,const Value& needle){
    if(haystack.is_string()&&needle.is_string()){
        const auto pos=haystack.as_string().find(needle.as_string());
        return pos==std::string::npos?-1.0:static_cast<double>(pos);
    }
    if(!haystack.is_array()||!haystack.as_array())return -1.0;
    const auto arr=haystack.as_array();
    const auto search=[&](const std::vector<Value>& values){
        for(std::size_t i=0;i<values.size();++i)if(values[i]==needle)return static_cast<double>(i);
        return -1.0;
    };
    if(!needle.is_array()&&!needle.is_map()){
        std::lock_guard lock(concurrency::ContainerLock::get_mutex(arr.get()));
        return search(*arr);
    }
    std::vector<Value> snapshot;
    {
        std::lock_guard lock(concurrency::ContainerLock::get_mutex(arr.get()));
        snapshot=*arr;
    }
    return search(snapshot);
}
inline bool sequence_contains(const Value& haystack,const Value& needle){
    if(haystack.is_map()&&haystack.as_map()&&needle.is_string()){
        const auto map=haystack.as_map();
        std::lock_guard lock(concurrency::ContainerLock::get_mutex(map.get()));
        return map->find(needle.as_string())!=map->end();
    }
    return sequence_index(haystack,needle)>=0.0;
}

inline Value string_join(const Value& input,const Value& separator){
    if(!input.is_array()||!input.as_array()||!separator.is_string())
        throw RuntimeError(Token{TokenType::Identifier,"join",0,0},"join() expects array and delimiter string.");
    const auto arr=input.as_array();const auto& delim=separator.as_string();
    const auto render=[&](const std::vector<Value>& values,std::size_t bytes){
        std::string result;result.reserve(bytes);
        bool first=true;
        for(const auto& item:values){
            if(!first)result+=delim;
            first=false;
            if(item.is_string())result+=item.as_string();else result+=item.to_string();
        }
        return Value(std::move(result));
    };
    std::vector<Value> snapshot;std::size_t bytes=0;
    {
        std::lock_guard lock(concurrency::ContainerLock::get_mutex(arr.get()));
        const auto limit=std::string{}.max_size();
        if(arr->size()>1){
            if(delim.size()>limit/(arr->size()-1))throw std::length_error("Joined string exceeds representable size.");
            bytes=(arr->size()-1)*delim.size();
        }
        bool nested=false;
        for(const auto& item:*arr){
            if(item.is_string()){
                const auto n=item.as_string().size();
                if(n>limit-bytes)throw std::length_error("Joined string exceeds representable size.");
                bytes+=n;
            }else if(item.is_array()||item.is_map())nested=true;
        }
        if(!nested)return render(*arr,bytes);
        snapshot=*arr;
    }
    return render(snapshot,bytes);
}


// Explicit linear byte operations; bulk arrays share the one-million
// element resource budget. Values 0..255 preserve binary data and NUL.
inline std::size_t append_string_bytes(const Value& array,std::string_view text){
    if(!array.is_array()||!array.as_array())throw RuntimeError(Token{TokenType::Identifier,"bytes_append_text",0,0},"bytes_append_text() expects an array and string.");
    auto data=array.as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(data.get()));
    const auto old=data->size();
    if(old>max_bulk_array_elements||text.size()>max_bulk_array_elements-old)
        throw RuntimeError(Token{TokenType::Identifier,"bytes_append_text",0,0},"Byte array exceeds one million elements.");
    const auto total=old+text.size();
    if(total>data->capacity())data->reserve(std::max(total,std::min(max_bulk_array_elements,std::min(data->capacity(),max_bulk_array_elements)*2)));
    for(unsigned char c:text)data->emplace_back(static_cast<double>(c));
    return total;
}
inline Value string_byte_values(const Value& text){
    if(!text.is_string())throw RuntimeError(Token{TokenType::Identifier,"string_to_bytes",0,0},"string_to_bytes() expects a string.");
    Value array(std::make_shared<std::vector<Value>>());
    append_string_bytes(array,text.as_string());return array;
}
inline Value string_from_byte_values(const Value& array){
    if(!array.is_array()||!array.as_array())throw RuntimeError(Token{TokenType::Identifier,"string_from_bytes",0,0},"string_from_bytes() expects an array.");
    const auto data=array.as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(data.get()));
    if(data->size()>max_bulk_array_elements)throw RuntimeError(Token{TokenType::Identifier,"string_from_bytes",0,0},"Byte array exceeds one million elements.");
    std::string result;result.reserve(data->size());
    for(const auto& v:*data){
        if(!v.is_number()||!std::isfinite(v.as_number())||v.as_number()<0||v.as_number()>255||std::trunc(v.as_number())!=v.as_number())
            throw RuntimeError(Token{TokenType::Identifier,"string_from_bytes",0,0},"Byte values must be integers in 0..255.");
        result.push_back(static_cast<char>(static_cast<unsigned char>(v.as_number())));
    }
    return Value(std::move(result));
}


// Legacy display-based collection utilities retain their comparison
// semantics (unlike structural contains/index_of). Snapshot only when
// a nested value might re-enter the same striped mutex.
inline bool display_array_contains(const Value& input,const Value& wanted){
    if(!input.is_array()||!input.as_array())return false;
    const auto needle=wanted.to_string();const auto arr=input.as_array();
    const auto search=[&](const std::vector<Value>& data){
        return std::any_of(data.begin(),data.end(),[&](const Value& v){return v.to_string()==needle;});
    };
    std::vector<Value> snapshot;
    {
        std::lock_guard lock(concurrency::ContainerLock::get_mutex(arr.get()));
        if(std::none_of(arr->begin(),arr->end(),[](const Value& v){return v.is_array()||v.is_map();}))
            return search(*arr);
        snapshot=*arr;
    }
    return search(snapshot);
}
inline Value unique_display(const Value& input){
    if(!input.is_array()||!input.as_array())return input;
    const auto arr=input.as_array();
    const auto collect=[](const std::vector<Value>& data){
        if(data.size()>max_bulk_array_elements)throw RuntimeError(Token{TokenType::Identifier,"unique",0,0},"unique() exceeds one million elements.");
        auto result=std::make_shared<std::vector<Value>>();
        std::unordered_set<std::string> seen;
        // Start modestly even for large repeated inputs, with normal
        // geometric growth for genuinely distinct values.
        seen.reserve(std::min<std::size_t>(data.size(),1024));result->reserve(std::min<std::size_t>(data.size(),1024));
        std::size_t bytes=0;constexpr std::size_t max_keys=64u*1024u*1024u;
        for(const auto& v:data){
            auto key=v.to_string();
            if(seen.find(key)!=seen.end())continue;
            if(key.size()>max_keys-bytes)throw RuntimeError(Token{TokenType::Identifier,"unique",0,0},"unique() display keys exceed 64 MiB.");
            bytes+=key.size();seen.emplace(std::move(key));result->push_back(v);
        }
        return Value(std::move(result));
    };
    std::vector<Value> snapshot;
    {
        std::lock_guard lock(concurrency::ContainerLock::get_mutex(arr.get()));
        if(arr->size()>max_bulk_array_elements)throw RuntimeError(Token{TokenType::Identifier,"unique",0,0},"unique() exceeds one million elements.");
        if(std::none_of(arr->begin(),arr->end(),[](const Value& v){return v.is_array()||v.is_map();}))
            return collect(*arr);
        snapshot=*arr;
    }
    return collect(snapshot);
}
inline Value flatten_one(const Value& input){
    if(!input.is_array()||!input.as_array())return input;
    const auto arr=input.as_array();std::vector<Value> outer;
    {
        std::lock_guard lock(concurrency::ContainerLock::get_mutex(arr.get()));
        if(arr->size()>max_bulk_array_elements)throw RuntimeError(Token{TokenType::Identifier,"flatten",0,0},"flatten() exceeds one million elements.");
        if(std::none_of(arr->begin(),arr->end(),[](const Value& v){return v.is_array();}))
            return Value(std::make_shared<std::vector<Value>>(*arr));
        outer=*arr;
    }
    auto result=std::make_shared<std::vector<Value>>();result->reserve(outer.size());
    const auto extend=[&](const std::vector<Value>& values){
        if(values.size()>max_bulk_array_elements-result->size())
            throw RuntimeError(Token{TokenType::Identifier,"flatten",0,0},"flatten() exceeds one million elements.");
        result->insert(result->end(),values.begin(),values.end());
    };
    for(const auto& item:outer){
        if(item.is_array()&&item.as_array()){
            const auto inner=item.as_array();
            // A direct self-reference reuses the coherent outer snapshot;
            // no recursive traversal. Other inner arrays are read once.
            if(inner==arr)extend(outer);
            else{std::lock_guard lock(concurrency::ContainerLock::get_mutex(inner.get()));extend(*inner);}
        }else{
            if(result->size()==max_bulk_array_elements)
                throw RuntimeError(Token{TokenType::Identifier,"flatten",0,0},"flatten() exceeds one million elements.");
            result->push_back(item);
        }
    }
    return Value(std::move(result));
}
inline Value sum_numbers(const Value& input){
    if(!input.is_array()||!input.as_array())return Value(0.0);
    const auto arr=input.as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(arr.get()));
    double result=0.0;for(const auto& v:*arr)if(v.is_number())result+=v.as_number();
    return Value(result);
}
inline Value extreme_number(const Value& input,bool minimum){
    if(!input.is_array()||!input.as_array())return Value();
    const auto arr=input.as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(arr.get()));
    if(arr->empty())return Value();
    const auto valid=[&](const Value& v){
        if(!v.is_number())throw RuntimeError(Token{TokenType::Identifier,minimum?"arr_min":"arr_max",0,0},"Array minimum/maximum requires numeric elements.");
        return v.as_number();
    };
    double result=valid(arr->front());
    for(std::size_t i=1;i<arr->size();++i){const double value=valid((*arr)[i]);if(minimum?value<result:value>result)result=value;}
    return Value(result);
}

} // namespace raven::builtin
