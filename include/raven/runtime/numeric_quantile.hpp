#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>
namespace raven::numeric {
inline constexpr std::size_t max_quantile_samples=1000000,max_quantile_positions=4096;
// R7 quantile, linear interpolation between neighboring sorted ranks.
// Takes ownership of the finite sample snapshot and sorts once.
inline std::vector<std::optional<double>> quantiles(std::vector<double> data,std::span<const double> positions){
    if(data.size()>max_quantile_samples||positions.size()>max_quantile_positions)
        throw std::invalid_argument("Quantile input exceeds its size limit.");
    for(double p:positions)if(!std::isfinite(p)||p<0||p>1)throw std::invalid_argument("Quantile positions must be finite and in 0..1.");
    for(double x:data)if(!std::isfinite(x))throw std::invalid_argument("Quantile samples must be finite.");
    std::vector<std::optional<double>> result;result.reserve(positions.size());
    if(data.empty()){result.resize(positions.size());return result;}
    if(positions.empty())return result;
    std::sort(data.begin(),data.end());
    for(double p:positions){
        if(p==0||data.size()==1){result.emplace_back(data.front());continue;}
        if(p==1){result.emplace_back(data.back());continue;}
        const double rank=p*static_cast<double>(data.size()-1);
        const auto lo=static_cast<std::size_t>(rank),hi=std::min(lo+1,data.size()-1);
        result.emplace_back(std::lerp(data[lo],data[hi],rank-static_cast<double>(lo)));
    }
    return result;
}
}
