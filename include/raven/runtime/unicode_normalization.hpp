#pragma once
#include "raven/runtime/utf8_scalar.hpp"
#include "raven/runtime/unicode_normalization_tables.hpp"
#include "raven/runtime/unicode_compat_tables.hpp"
#include <algorithm>
#include <optional>
#include <stdexcept>
#include <vector>
namespace raven::unicode_normalization {
inline constexpr std::size_t max_normalized_scalars=1000000;
inline constexpr std::uint32_t s_base=0xac00,l_base=0x1100,v_base=0x1161,t_base=0x11a7,l_count=19,v_count=21,t_count=28,n_count=v_count*t_count,s_count=l_count*n_count;
inline std::uint8_t combining(std::uint32_t cp) noexcept {
    const auto& r=tables::classes;std::size_t lo=0,hi=r.size();
    while(lo<hi){const auto mid=lo+(hi-lo)/2;if(r[mid].last<cp)lo=mid+1;else hi=mid;}
    return lo<r.size()&&r[lo].first<=cp?r[lo].category:0;
}
inline void push(std::vector<std::uint32_t>& out,std::uint32_t cp){
    if(out.size()==max_normalized_scalars)throw std::invalid_argument("Normalization exceeds one million decomposed scalars.");
    out.push_back(cp);
}
inline void decompose(std::vector<std::uint32_t>& out,std::uint32_t cp,bool compatibility=false){
    if(compatibility){
        namespace k=unicode_compat::tables;
        if(const auto* m=k::find(k::decompose,cp)){
            for(std::size_t i=0;i<m->length;++i)push(out,k::decompose_values[m->offset+i]);
            return;
        }
    }
    if(cp>=s_base&&cp<s_base+s_count){
        const auto index=cp-s_base;
        push(out,l_base+index/n_count);push(out,v_base+(index%n_count)/t_count);
        if(index%t_count)push(out,t_base+index%t_count);
        return;
    }
    const auto& d=tables::decompositions;
    const auto it=std::lower_bound(d.begin(),d.end(),cp,[](const auto& e,std::uint32_t x){return e.source<x;});
    if(it!=d.end()&&it->source==cp){for(std::size_t i=0;i<it->length;++i)push(out,it->target[i]);}
    else push(out,cp);
}
inline std::optional<std::uint32_t> compose(std::uint32_t a,std::uint32_t b) noexcept{
    if(a>=l_base&&a<l_base+l_count&&b>=v_base&&b<v_base+v_count)
        return s_base+(a-l_base)*n_count+(b-v_base)*t_count;
    if(a>=s_base&&a<s_base+s_count&&(a-s_base)%t_count==0&&b>t_base&&b<t_base+t_count)
        return a+(b-t_base);
    const auto& t=tables::compositions;const auto key=std::pair{a,b};
    const auto it=std::lower_bound(t.begin(),t.end(),key,[](const auto& e,const auto& k){return std::pair{e.first,e.second}<k;});
    if(it!=t.end()&&it->first==a&&it->second==b)return it->result;
    return std::nullopt;
}
inline std::string normalize(std::string_view input,bool composed,bool compatibility=false){
    // An input with more than four million bytes must exceed the
    // decomposed scalar limit even if every input scalar is four bytes.
    if(input.size()>4*max_normalized_scalars)throw std::invalid_argument("Normalization input exceeds scalar limit.");
    if(std::none_of(input.begin(),input.end(),[](unsigned char c){return c>=128;})){
        if(input.size()>max_normalized_scalars)throw std::invalid_argument("Normalization exceeds one million decomposed scalars.");
        return std::string(input);
    }
    std::vector<std::uint32_t> data;data.reserve(std::min(input.size(),max_normalized_scalars));
    for(std::size_t i=0;i<input.size();){
        const auto cp=utf8::decode(input,i);if(!cp.width)throw std::invalid_argument("Invalid UTF-8 for normalization.");
        decompose(data,cp.value,compatibility);i+=cp.width;
    }
    const auto less=[](auto a,auto b){return combining(a)<combining(b);};
    const auto reorder=[&](std::size_t a,std::size_t b){
        auto first=data.begin()+a,last=data.begin()+b;
        if(b-a>1&&!std::is_sorted(first,last,less))std::stable_sort(first,last,less);
    };
    std::size_t begin=0;
    for(std::size_t i=0;i<data.size();++i)if(combining(data[i])==0){reorder(begin,i);begin=i+1;}
    reorder(begin,data.size());
    if(composed){
        std::size_t write=0,starter=0;bool have_starter=false;std::uint8_t last=0;
        for(std::size_t i=0;i<data.size();++i){
            const auto cp=data[i];const auto cc=combining(cp);
            if(have_starter&&(last<cc||last==0)){
                if(const auto joined=compose(data[starter],cp)){data[starter]=*joined;continue;}
            }
            if(cc==0){starter=write;have_starter=true;}
            data[write++]=cp;last=cc;
        }
        data.resize(write);
    }
    std::string out;out.reserve(input.size());
    for(auto cp:data)utf8::append(out,cp);
    return out;
}
}
