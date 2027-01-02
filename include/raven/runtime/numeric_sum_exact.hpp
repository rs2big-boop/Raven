#pragma once
#include "raven/runtime/numeric_dot.hpp"

namespace raven::numeric {
// Each finite binary64 summand is exactly an integer shifted into the
// shared fixed-point accumulator. No multiplication or vector of ones.
template<class Poll>
double sum_exact(std::span<const double> values,Poll poll){
    if(values.size()>max_vector_elements)throw std::invalid_argument("Sum exceeds one million elements.");
    dot_detail::Acc pos{},neg{};
    for(std::size_t i=0;i<values.size();++i){
        if((i&4095u)==0)poll();
        if(!std::isfinite(values[i]))throw std::invalid_argument("Sum values must be finite.");
        const auto x=dot_detail::parts(values[i]);
        if(!x.mantissa)continue;
        dot_detail::add_product(x.negative?neg:pos,x.mantissa,0,static_cast<unsigned>(x.exponent-dot_detail::base_exp));
    }
    const int order=dot_detail::compare(pos,neg);
    if(!order)return 0.;
    try{
        return order>0?dot_detail::round(dot_detail::subtract(pos,neg),false):
            dot_detail::round(dot_detail::subtract(neg,pos),true);
    }catch(const std::invalid_argument&){throw std::invalid_argument("Exact sum is not finite.");}
}
}
