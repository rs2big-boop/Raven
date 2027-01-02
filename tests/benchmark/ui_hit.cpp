#include "raven/graphics/ui.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <random>
#include <utility>
#include <vector>

namespace ui=raven::graphics::ui;
using Clock=std::chrono::steady_clock;

bool measure(const char* name,ui::TreeHandle tree,int width,int height){
    ui::layout(tree,width,height);
    const auto stat=ui::stats(tree);
    std::vector<ui::Rect> bounds;
    for(ui::NodeId id=0;id<stat.nodes;++id)bounds.push_back(ui::rect(tree,id));
    const auto oracle=[&](int x,int y){
        for(std::size_t i=bounds.size();i-->0;){
            const auto b=bounds[i];
            if(x>=b.x&&y>=b.y&&x<b.x+b.width&&y<b.y+b.height)return static_cast<ui::NodeId>(i);
        }
        return ui::no_node;
    };
    std::mt19937 rng(0x81752);
    std::vector<std::pair<int,int>> points;
    std::uint64_t expected=0;
    for(int i=0;i<100000;++i){
        int x=rng()%width,y=rng()%height;
        points.emplace_back(x,y);
        expected+=oracle(x,y);
    }
    const auto expected_fixed=std::uint64_t(oracle(0,0))*points.size();
    std::vector<double> random,fixed,relayout;
    for(int sample=0;sample<6;++sample){
        std::uint64_t sum=0,repeated=0;
        auto start=Clock::now();
        for(const auto& [x,y]:points)sum+=ui::hit(tree,x,y);
        auto middle=Clock::now();
        for(std::size_t i=0;i<points.size();++i)repeated+=ui::hit(tree,0,0);
        auto end=Clock::now();
        if(sum!=expected||repeated!=expected_fixed)return false;
        if(sample){
            random.push_back(std::chrono::duration<double,std::milli>(middle-start).count());
            fixed.push_back(std::chrono::duration<double,std::milli>(end-middle).count());
        }
        start=Clock::now();
        for(int i=0;i<1000;++i)if(!ui::layout(tree,width-1+i%2,height))return false;
        end=Clock::now();
        if(sample)relayout.push_back(std::chrono::duration<double,std::milli>(end-start).count());
    }
    const auto median=[](std::vector<double>& values){
        std::sort(values.begin(),values.end());return values[values.size()/2];
    };
    std::cout<<name<<" nodes="<<stat.nodes<<" node_bytes="<<stat.capacity_bytes
             <<" index_bytes="<<stat.hit_index_capacity_bytes
             <<" random_100k_ms="<<median(random)<<" fixed_100k_ms="<<median(fixed)
             <<" relayout_1000_ms="<<median(relayout)<<" exact_sum="<<expected<<"\n";
    ui::close(tree);
    return true;
}

int main(){
    using D=ui::Direction;
    auto tree=ui::create({D::Column,0,0,0,0,0});
    for(int i=1;i<8192;++i)ui::add(tree,0,{D::Leaf,0,1,1,0,0});
    if(!measure("flat8192",tree,4096,4096))return 1;
    tree=ui::create({D::Column,0,0,0,0,0});
    for(int y=0;y<64;++y){
        auto row=ui::add(tree,0,{D::Row,0,0,1,0,0});
        for(int x=0;x<64;++x)ui::add(tree,row,{D::Leaf,0,0,1,0,0});
    }
    if(!measure("grid64x64",tree,4096,4096))return 2;
    tree=ui::create({D::Column,0,0,0,0,0});
    for(int i=0;i<8;++i)ui::add(tree,0,{D::Leaf,0,1,1,0,0});
    if(!measure("small8",tree,256,256))return 3;
}
