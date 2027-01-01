#include "raven/graphics/ui.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <vector>
namespace gfx=raven::graphics;namespace ui=gfx::ui;
using D=ui::Direction;using K=ui::WidgetKind;using Clock=std::chrono::steady_clock;
constexpr int width=320,height=360,rows=1000,row_height=24,pool_count=18;
struct List {ui::TreeHandle tree;gfx::Handle canvas;std::vector<ui::NodeId> slots;bool virtualized;};
void require(bool ok){if(!ok)throw std::runtime_error("virtual row benchmark mismatch");}
List make(bool virtualized){
    auto t=ui::create({D::Column,0,0,0,0,2});ui::scrollable(t,0,true);ui::scrollbar(t,0,true);
    if(virtualized)ui::virtual_rows(t,0,rows,row_height);
    std::vector<ui::NodeId> slots;
    for(int i=0;i<(virtualized?pool_count:rows);++i){auto slot=ui::add(t,0,{D::Leaf,0,row_height,0,0,0});slots.push_back(slot);ui::widget(t,slot,{K::Button,std::to_string(i),true,false});}
    ui::layout(t,width,height);ui::damage_repaint(t,true);return {t,gfx::canvas(width,height),std::move(slots),virtualized};
}
void step(List& list,int offset){
    ui::set_scroll(list.tree,0,offset);
    if(list.virtualized){const auto range=ui::virtual_range(list.tree,0);if(ui::virtual_start(list.tree,0,range.first)){
        for(auto slot:list.slots){const auto index=ui::virtual_index(list.tree,0,slot);ui::widget(list.tree,slot,{K::Button,index<0?"":std::to_string(index),true,false});}
    }}
    ui::render(list.tree,list.canvas);
}
void compare(const List& a,const List& b){for(int y=0;y<height;++y)for(int x=0;x<width;++x)require(gfx::get_pixel(a.canvas,x,y)==gfx::get_pixel(b.canvas,x,y));}
std::size_t tracked_bytes(const ui::Stats& s){return s.capacity_bytes+s.widget_capacity_bytes+s.paint_capacity_bytes+s.hit_index_capacity_bytes+s.scroll_capacity_bytes+s.placeholder_capacity_bytes+s.image_capacity_bytes+s.image_paint_capacity_bytes+s.label_bytes+s.placeholder_bytes;}
void measure(const char* label,List& list){
    std::vector<double> ms;ms.reserve(200);auto before=ui::stats(list.tree);
    for(int i=0;i<200;++i){auto t=Clock::now();step(list,(i+1)*87);ms.push_back(std::chrono::duration<double,std::milli>(Clock::now()-t).count());}
    auto after=ui::stats(list.tree);std::sort(ms.begin(),ms.end());std::cout<<label<<": p95 "<<ms[189]<<" ms, "<<after.nodes<<" nodes, "<<tracked_bytes(after)<<" tracked tree bytes, "<<after.paint_pixels-before.paint_pixels<<" repaint pixels\n";
}
int main(int argc,char**){
    auto full=make(false),pool=make(true);const auto max=ui::scroll_info(full.tree,0).maximum;require(max==ui::scroll_info(pool.tree,0).maximum);
    for(int i=0;i<13;++i){const int offset=i==12?max:i*1331;step(full,offset);step(pool,offset);compare(full,pool);}
    step(full,0);step(pool,0);
    if(argc>1){measure("Virtual row pool",pool);measure("Full retained list",full);}
    else {measure("Full retained list",full);measure("Virtual row pool",pool);}
    ui::virtual_rows(pool.tree,0,1000000,row_height);ui::layout(pool.tree,width,height);step(pool,13000005);const auto large=ui::stats(pool.tree);
    std::cout<<"Exact references: 13 frames; 1000000 logical rows, "<<large.nodes<<" nodes, "<<tracked_bytes(large)<<" tracked tree bytes\n";
    ui::close(full.tree);ui::close(pool.tree);gfx::close(full.canvas);gfx::close(pool.canvas);
}
