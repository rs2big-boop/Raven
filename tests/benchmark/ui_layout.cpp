#include "raven/graphics/ui.hpp"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <vector>

namespace ui=raven::graphics::ui;
using Clock=std::chrono::steady_clock;

int main(){
    const auto tree=ui::create({ui::Direction::Column,0,0,0,0,0});
    for(std::size_t i=1;i<4096;++i)ui::add(tree,0,{ui::Direction::Leaf,0,1,1,0,0});
    std::vector<double> changed,cached;
    for(int sample=0;sample<8;++sample){
        const auto start=Clock::now();
        for(int i=0;i<1000;++i)if(!ui::layout(tree,800+i%2,600))return 1;
        const auto middle=Clock::now();
        for(int i=0;i<100000;++i)if(ui::layout(tree,801,600))return 2;
        const auto end=Clock::now();
        if(sample){
            changed.push_back(std::chrono::duration<double,std::milli>(middle-start).count());
            cached.push_back(std::chrono::duration<double,std::milli>(end-middle).count());
        }
    }
    std::sort(changed.begin(),changed.end());
    std::sort(cached.begin(),cached.end());
    const auto s=ui::stats(tree);
    const auto last=ui::rect(tree,4095);
    if(last.y+last.height!=600||s.layout_passes!=8000||s.cache_hits!=800000)return 3;
    std::cout<<"nodes="<<s.nodes<<" reserved_node_bytes="<<s.capacity_bytes
             <<" median_1000_relayouts_ms="<<changed[3]
             <<" median_100000_cache_hits_ms="<<cached[3]
             <<" layout_passes="<<s.layout_passes<<" cache_hits="<<s.cache_hits<<"\n";
    ui::close(tree);
}
