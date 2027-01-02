#pragma once
#include "raven/graphics/engine.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

namespace raven::graphics::detail {
// Fixed-size damage plan across draw calls. Regions can overlap when a
// bounding union would upload more pixels than updating both separately.
class DamageRegions {
    std::array<UiDamage,8> data_{};
    std::size_t size_=0;
    static std::uint64_t area(UiDamage r){return static_cast<std::uint64_t>(r.width)*r.height;}
    static UiDamage united(UiDamage a,UiDamage b){
        const int x=std::min(a.x,b.x),y=std::min(a.y,b.y);
        return {x,y,std::max(a.x+a.width,b.x+b.width)-x,std::max(a.y+a.height,b.y+b.height)-y};
    }
public:
    void reset(){size_=0;}
    std::span<const UiDamage> regions()const{return {data_.data(),size_};}
    // false requests a full update. All extents are clipped before storing.
    bool add(UiDamage r,int w,int h){
        const auto clamp=[](std::int64_t n,int end){return static_cast<int>(std::clamp<std::int64_t>(n,0,end));};
        const int x=clamp(r.x,w),y=clamp(r.y,h);
        const int right=clamp(static_cast<std::int64_t>(r.x)+r.width,w),bottom=clamp(static_cast<std::int64_t>(r.y)+r.height,h);
        if(right<=x||bottom<=y)return true;
        r={x,y,right-x,bottom-y};const bool had_pending=size_!=0;
        for(std::size_t i=0;i<size_;){
            auto merged=united(r,data_[i]);
            if(area(merged)<=area(r)+area(data_[i])){
                r=merged;data_[i]=data_[--size_];i=0;
            }else ++i;
        }
        if(size_==data_.size()){reset();return false;}
        data_[size_++]=r;
        std::uint64_t pixels=0;for(const auto rect:regions())pixels+=area(rect);
        if(had_pending&&pixels>static_cast<std::uint64_t>(w)*h/2){reset();return false;}
        return true;
    }
};
}
