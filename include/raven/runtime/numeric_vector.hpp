#pragma once
#include "raven/runtime/numeric_statistics.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>
#include <stdexcept>
#include <vector>

namespace raven::numeric {
inline constexpr std::size_t max_vector_elements=1000000;
struct VectorNorm {double scale=0,scaled_norm=0;};
// Two passes over a finite, contiguous snapshot. Scaling prevents raw
// squares from overflowing/underflowing; compensation reduces summation error.
template<class Poll>
VectorNorm vector_norm_parts(std::span<const double> values,Poll poll){
    if(values.size()>max_vector_elements)throw std::invalid_argument("Vector exceeds one million elements.");
    double scale=0;
    for(std::size_t i=0;i<values.size();++i){
        if((i&4095u)==0)poll();
        const double x=values[i];
        if(!std::isfinite(x))throw std::invalid_argument("Vector values must be finite.");
        scale=std::max(scale,std::abs(x));
    }
    if(scale==0)return {};
    Compensated squares;
    for(std::size_t i=0;i<values.size();++i){
        if((i&4095u)==0)poll();
        const double a=values[i]/scale;
        squares.add(a*a);
    }
    return {scale,std::sqrt(squares.value())};
}
template<class Poll>
double vector_norm(std::span<const double> values,Poll poll){
    const auto parts=vector_norm_parts(values,poll);
    const double result=parts.scale*parts.scaled_norm;
    if(!std::isfinite(result))throw std::invalid_argument("Vector norm is not finite.");
    return result;
}
template<class Poll>
std::vector<double> vector_normalize(std::span<const double> values,Poll poll){
    const auto parts=vector_norm_parts(values,poll);
    if(parts.scale==0)throw std::invalid_argument("A zero vector cannot be normalized.");
    std::vector<double> out;out.reserve(values.size());
    for(std::size_t i=0;i<values.size();++i){
        if((i&4095u)==0)poll();
        // Never form the unscaled norm; it may exceed double's range
        // even though all unit-vector coordinates are representable.
        out.push_back((values[i]/parts.scale)/parts.scaled_norm);
    }
    return out;
}
}
