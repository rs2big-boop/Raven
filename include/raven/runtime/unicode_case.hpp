#pragma once
#include "raven/runtime/utf8_scalar.hpp"
#include "raven/runtime/unicode_case_tables.hpp"
#include "raven/runtime/unicode_compat_tables.hpp"
#include <algorithm>
#include <stdexcept>
namespace raven::unicode_case {
inline constexpr std::size_t max_case_bytes=64u*1024u*1024u;
inline std::uint8_t context(std::uint32_t cp) noexcept{
    const auto& r=tables::context;std::size_t lo=0,hi=r.size();
    while(lo<hi){const auto mid=lo+(hi-lo)/2;if(r[mid].last<cp)lo=mid+1;else hi=mid;}
    return lo<r.size()&&r[lo].first<=cp?r[lo].kind:0;
}
template<class Table>
const tables::Mapping* lookup(const Table& t,std::uint32_t cp) noexcept{
    const auto it=std::lower_bound(t.begin(),t.end(),cp,[](const auto& m,std::uint32_t x){return m.source<x;});
    return it!=t.end()&&it->source==cp?&*it:nullptr;
}
inline void append_checked(std::string& out,std::uint32_t cp){
    const std::size_t width=cp<0x80?1:cp<0x800?2:cp<0x10000?3:4;
    if(width>max_case_bytes-out.size())throw std::invalid_argument("Unicode casing output exceeds 64 MiB.");
    utf8::append(out,cp);
}
inline std::string convert(std::string_view input,bool upper){
    if(input.size()>max_case_bytes)throw std::invalid_argument("Unicode casing input exceeds 64 MiB.");
    if(std::none_of(input.begin(),input.end(),[](unsigned char c){return c>=128;})){
        std::string out(input);
        for(auto& ch:out){
            if(upper&&ch>='a'&&ch<='z')ch=static_cast<char>(ch-'a'+'A');
            else if(!upper&&ch>='A'&&ch<='Z')ch=static_cast<char>(ch-'A'+'a');
        }
        return out;
    }
    std::string out;out.reserve(input.size());bool preceded_cased=false;
    for(std::size_t i=0;i<input.size();){
        const auto cp=utf8::decode(input,i);
        if(!cp.width)throw std::invalid_argument("Invalid UTF-8 for Unicode casing.");
        bool handled=false;
        if(!upper&&cp.value==0x3a3&&preceded_cased){
            bool following_cased=false;
            // Final_Sigma default contextual rule; each lookahead stops
            // at the first nonignored character (a subsequent sigma is
            // cased), so ignored runs are not repeatedly rescanned.
            for(std::size_t p=i+cp.width;p<input.size();){
                const auto next=utf8::decode(input,p);
                if(!next.width)throw std::invalid_argument("Invalid UTF-8 for Unicode casing.");
                const auto kind=context(next.value);if(kind!=2){following_cased=kind==1;break;}p+=next.width;
            }
            if(!following_cased){append_checked(out,0x3c2);handled=true;}
        }
        if(!handled){
            const auto* m=upper?lookup(tables::upper,cp.value):lookup(tables::lower,cp.value);
            if(m){for(std::size_t j=0;j<m->length;++j)append_checked(out,m->target[j]);}
            else append_checked(out,cp.value);
        }
        if(!upper){const auto kind=context(cp.value);if(kind!=2)preceded_cased=kind==1;}
        i+=cp.width;
    }
    return out;
}

inline std::string fold(std::string_view input){
    if(input.size()>max_case_bytes)throw std::invalid_argument("Unicode casefold input exceeds 64 MiB.");
    if(std::none_of(input.begin(),input.end(),[](unsigned char c){return c>=128;}))return convert(input,false);
    std::string out;out.reserve(input.size());
    namespace k=unicode_compat::tables;
    for(std::size_t i=0;i<input.size();){
        const auto cp=utf8::decode(input,i);
        if(!cp.width)throw std::invalid_argument("Invalid UTF-8 for Unicode casefold.");
        if(const auto* m=k::find(k::fold,cp.value)){
            for(std::size_t j=0;j<m->length;++j)append_checked(out,k::fold_values[m->offset+j]);
        }else append_checked(out,cp.value);
        i+=cp.width;
    }
    return out;
}
}
