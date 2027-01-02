#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <stdexcept>
namespace raven::numeric {
struct Statistics {double mean=0,variance=0,deviation=0;};
// Neumaier's compensated sum, used only for bounded normalized values.
struct Compensated {
    double sum=0,correction=0;
    void add(double x) noexcept {
        const double t=sum+x;
        correction+=std::abs(sum)>=std::abs(x)?(sum-t)+x:(x-t)+sum;
        sum=t;
    }
    double value() const noexcept{return sum+correction;}
};
// Caller provides a coherent finite numeric sequence. No intermediate
// unscaled sum or squared raw value can overflow.
template<class Get>
Statistics statistics(std::size_t n,Get get,bool spread=true){
    if(!n)return {};
    double scale=0;
    for(std::size_t i=0;i<n;++i){
        const double x=get(i);
        if(!std::isfinite(x))throw std::invalid_argument("Statistics require finite numbers.");
        scale=std::max(scale,std::abs(x));
    }
    if(scale==0)return {};
    const double pivot=get(0);
    const auto offset=[&](double x){
        // Direct subtraction retains small differences near a huge common
        // baseline; opposite large extremes need the scaled fallback.
        const double d=x-pivot;
        return std::isfinite(d)?d/scale:x/scale-pivot/scale;
    };
    Compensated mean,offset_mean;
    for(std::size_t i=0;i<n;++i){const double x=get(i);mean.add(x/scale);if(spread)offset_mean.add(offset(x));}
    const auto count=static_cast<double>(n);
    Statistics result;result.mean=std::clamp(mean.value()/count,-1.0,1.0)*scale;
    if(!spread||n<2)return result;
    const auto center=offset_mean.value()/count;Compensated squares;
    for(std::size_t i=0;i<n;++i){const auto d=offset(get(i))-center;squares.add(d*d);}
    // Population standard deviation cannot exceed max absolute input.
    const auto normalized=std::sqrt(std::clamp(squares.value()/count,0.0,1.0));
    result.deviation=normalized*scale;
    result.variance=result.deviation*result.deviation;
    return result;
}
}
