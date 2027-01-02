#pragma once
#include "raven/runtime/numeric_dot.hpp"

namespace raven::numeric {
// Euclidean distance with a scaled, compensated sum of squared binary64
// differences. A difference that overflows already exceeds any finite norm.
template<class Poll>
double vector_distance(std::span<const double> a,std::span<const double> b,Poll poll){
    if(a.size()!=b.size())throw std::invalid_argument("Distance vectors must have equal lengths.");
    if(a.size()>max_vector_elements)throw std::invalid_argument("Vector exceeds one million elements.");
    double scale=0;
    for(std::size_t i=0;i<a.size();++i){
        if((i&4095u)==0)poll();
        if(!std::isfinite(a[i])||!std::isfinite(b[i]))throw std::invalid_argument("Vector values must be finite.");
        const auto difference=a[i]-b[i];
        if(!std::isfinite(difference))throw std::invalid_argument("Vector distance is not finite.");
        scale=std::max(scale,std::abs(difference));
    }
    if(!scale)return 0.;
    Compensated squares;
    for(std::size_t i=0;i<a.size();++i){
        if((i&4095u)==0)poll();
        const double d=(a[i]-b[i])/scale;squares.add(d*d);
    }
    const auto result=scale*std::sqrt(squares.value());
    if(!std::isfinite(result))throw std::invalid_argument("Vector distance is not finite.");
    return result;
}
// Each 3D cross-product component is an exactly accumulated difference
// of two binary64 products, rounded once even under huge cancellation.
template<class Poll>
std::array<double,3> vector_cross3(std::span<const double> a,std::span<const double> b,Poll poll){
    if(a.size()!=3||b.size()!=3)throw std::invalid_argument("Cross product requires two three-component vectors.");
    std::array<double,3> result{};
    for(std::size_t i=0;i<3;++i){
        const auto j=(i+1)%3,k=(i+2)%3;
        const std::array<double,2> left{a[j],-a[k]},right{b[k],b[j]};
        result[i]=vector_dot(left,right,poll);
    }
    return result;
}
}
