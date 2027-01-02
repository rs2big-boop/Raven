#pragma once
#include "raven/runtime/numeric_vector.hpp"
#include <array>
#include <bit>
#include <cstdint>
#include <limits>
#include <utility>

namespace raven::numeric {
namespace dot_detail {
// Finite binary64 products are integer multiples of 2^-2148. The
// largest product is below 2^2048; one million terms add fewer than
// 20 carry bits. 67 words (4288 bits) cover this range exactly.
static_assert(std::numeric_limits<double>::is_iec559&&std::numeric_limits<double>::digits==53&&sizeof(double)==8);
inline constexpr int base_exp=-2148;
using Acc=std::array<std::uint64_t,67>;
struct Parts{std::uint64_t mantissa;int exponent;bool negative;};
inline Parts parts(double x){
    const auto raw=std::bit_cast<std::uint64_t>(x);
    const auto exponent=static_cast<int>((raw>>52)&0x7ffu);
    const auto fraction=raw&((std::uint64_t(1)<<52)-1);
    return {fraction|(exponent?std::uint64_t(1)<<52:0),exponent?exponent-1075:-1074,(raw>>63)!=0};
}
// Portable 53x53 -> 106 bit product (no compiler-specific 128-bit type).
inline std::pair<std::uint64_t,std::uint64_t> product(std::uint64_t a,std::uint64_t b){
    constexpr std::uint64_t mask=0xffffffffu;
    const auto a0=a&mask,a1=a>>32,b0=b&mask,b1=b>>32;
    auto t=a0*b0;const auto w0=t&mask;
    t=a1*b0+(t>>32);const auto w1=t&mask,w2=t>>32;
    t=a0*b1+w1;
    return {(t<<32)|w0,a1*b1+w2+(t>>32)};
}
inline void add_word(Acc& a,std::size_t i,std::uint64_t v){
    while(v){
        if(i>=a.size())throw std::logic_error("Dot accumulator capacity exceeded.");
        const auto old=a[i];a[i]+=v;v=a[i]<old?1:0;++i;
    }
}
inline void add_product(Acc& a,std::uint64_t lo,std::uint64_t hi,unsigned shift){
    const std::size_t i=shift/64;const unsigned r=shift%64;
    if(!r){add_word(a,i,lo);add_word(a,i+1,hi);return;}
    add_word(a,i,lo<<r);
    add_word(a,i+1,(lo>>(64-r))|(hi<<r));
    add_word(a,i+2,hi>>(64-r));
}
inline int compare(const Acc& a,const Acc& b){
    for(std::size_t i=a.size();i-->0;)if(a[i]!=b[i])return a[i]<b[i]?-1:1;
    return 0;
}
inline Acc subtract(const Acc& a,const Acc& b){
    Acc out{};std::uint64_t borrow=0;
    for(std::size_t i=0;i<a.size();++i){
        const auto t=a[i]-b[i];const auto current=t-borrow;
        borrow=(a[i]<b[i])||(t<borrow);out[i]=current;
    }
    return out;
}
inline int highest(const Acc& a){
    for(std::size_t i=a.size();i-->0;)if(a[i])return static_cast<int>(i*64+63-std::countl_zero(a[i]));
    return -1;
}
inline std::uint64_t extract(const Acc& a,unsigned shift){
    const std::size_t i=shift/64;const unsigned r=shift%64;
    return (a[i]>>r)|(r&&i+1<a.size()?a[i+1]<<(64-r):0);
}
inline bool bit(const Acc& a,unsigned n){return (a[n/64]>>(n%64))&1u;}
inline bool any_below(const Acc& a,unsigned n){
    const auto word=n/64;for(unsigned i=0;i<word;++i)if(a[i])return true;
    return n%64&&(a[word]&((std::uint64_t(1)<<(n%64))-1));
}
inline double round(const Acc& a,bool negative){
    const int h=highest(a);
    if(h<0)return 0.;
    if(h+base_exp>1023)throw std::invalid_argument("Vector dot product is not finite.");
    // Keep 53 leading bits for normal results, or the fixed subnormal
    // quantum 2^-1074. Round once, nearest with ties to even.
    const unsigned shift=static_cast<unsigned>(std::max(h-52,-1074-base_exp));
    auto mantissa=extract(a,shift);
    if(bit(a,shift-1)&&(any_below(a,shift-1)||(mantissa&1u)))++mantissa;
    if(mantissa&&static_cast<int>(std::bit_width(mantissa))-1+static_cast<int>(shift)+base_exp>1023)
        throw std::invalid_argument("Vector dot product is not finite.");
    const auto result=std::ldexp(static_cast<double>(mantissa),static_cast<int>(shift)+base_exp);
    if(!std::isfinite(result))throw std::invalid_argument("Vector dot product is not finite.");
    return negative?-result:result;
}
}
template<class Poll>
double vector_dot(std::span<const double> a,std::span<const double> b,Poll poll){
    if(a.size()!=b.size())throw std::invalid_argument("Dot product vectors must have equal lengths.");
    if(a.size()>max_vector_elements)throw std::invalid_argument("Vector exceeds one million elements.");
    dot_detail::Acc pos{},neg{};
    for(std::size_t i=0;i<a.size();++i){
        if((i&4095u)==0)poll();
        if(!std::isfinite(a[i])||!std::isfinite(b[i]))throw std::invalid_argument("Vector values must be finite.");
        const auto x=dot_detail::parts(a[i]),y=dot_detail::parts(b[i]);
        if(!x.mantissa||!y.mantissa)continue;
        const auto [lo,hi]=dot_detail::product(x.mantissa,y.mantissa);
        auto& accumulator=x.negative!=y.negative?neg:pos;
        dot_detail::add_product(accumulator,lo,hi,static_cast<unsigned>(x.exponent+y.exponent-dot_detail::base_exp));
    }
    const int order=dot_detail::compare(pos,neg);
    if(!order)return 0.;
    return order>0?dot_detail::round(dot_detail::subtract(pos,neg),false):dot_detail::round(dot_detail::subtract(neg,pos),true);
}
}
