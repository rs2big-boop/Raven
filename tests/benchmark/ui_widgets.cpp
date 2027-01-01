#include "raven/graphics/ui.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <vector>
namespace ui=raven::graphics::ui;
namespace gfx=raven::graphics;
using Clock=std::chrono::steady_clock;
int main(int argc,char** argv){
    auto tree=ui::create({ui::Direction::Column,0,0,0,4,2});
    ui::NodeId changed=ui::no_node;
    for(int y=0;y<16;++y){
        auto row=ui::add(tree,0,{ui::Direction::Row,0,0,1,0,2});
        for(int x=0;x<16;++x){
            auto node=ui::add(tree,row,{ui::Direction::Leaf,0,0,1,0,0});
            ui::widget(tree,node,{ui::WidgetKind::Button,"OK",true,false});
            if(x==7&&y==7)changed=node;
        }
    }
    gfx::font::Handle font=0;
    if(argc>1){
        if(!gfx::font::available())return 3;
        font=argc>2&&std::string_view(argv[2])=="shaped"?gfx::font::load_shaped(argv[1],16):gfx::font::load(argv[1],16);
        ui::set_font(tree,font);
    }
    auto canvas=gfx::canvas(1024,768);
    ui::layout(tree,1024,768);
    std::vector<double> full,cached;
    for(int i=0;i<8;++i){
        auto start=Clock::now();
        for(int n=0;n<100;++n)if(!ui::render(tree,canvas,true))return 1;
        auto mid=Clock::now();
        for(int n=0;n<100000;++n)if(ui::render(tree,canvas,false))return 2;
        auto end=Clock::now();
        if(i){
            full.push_back(std::chrono::duration<double,std::milli>(mid-start).count());
            cached.push_back(std::chrono::duration<double,std::milli>(end-mid).count());
        }
    }
    std::sort(full.begin(),full.end());std::sort(cached.begin(),cached.end());
    const auto s=ui::stats(tree);
    std::cout<<"widgets="<<s.widgets<<" layout_bytes="<<s.capacity_bytes
             <<" widget_record_bytes="<<s.widget_capacity_bytes<<" paint_bytes="<<s.paint_capacity_bytes
             <<" label_bytes="<<s.label_bytes<<" median_100_full_frames_ms="<<full[3]
             <<" median_100000_cached_frames_ms="<<cached[3]<<" paint_passes="<<s.paint_passes
             <<" paint_hits="<<s.paint_hits<<"\n";
    std::vector<double> full_edit,partial_edit;
    for(int sample=0;sample<8;++sample){
        for(int route=0;route<2;++route){
            const bool partial=(sample+route)%2!=0;
            ui::damage_repaint(tree,partial);ui::widget(tree,changed,{ui::WidgetKind::Button,"OK",true,false});ui::render(tree,canvas,true);
            const auto start=Clock::now();
            for(int n=0;n<100;++n){
                ui::widget(tree,changed,{ui::WidgetKind::Button,n%2?"OK":"GO",true,false});
                if(!ui::render(tree,canvas,false))return 4;
            }
            const auto ms=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
            if(sample)(partial?partial_edit:full_edit).push_back(ms);
            if(partial&&ui::stats(tree).last_paint_pixels>=1024u*768)return 5;
        }
    }
    std::sort(full_edit.begin(),full_edit.end());std::sort(partial_edit.begin(),partial_edit.end());
    std::cout<<"median_100_one_widget_full_ms="<<full_edit[3]<<" median_100_one_widget_damage_ms="<<partial_edit[3]
             <<" speedup="<<full_edit[3]/partial_edit[3]<<"\n";
    if(font){
        const auto f=gfx::font::stats(font);
        std::cout<<"font_glyphs="<<f.glyphs<<" font_mask_bytes="<<f.mask_bytes<<" font_file_bytes="<<f.file_bytes
                 <<" font_hits="<<f.hits<<" font_misses="<<f.misses<<" font_evictions="<<f.evictions<<" shape_runs="<<f.shaped_runs<<" shape_bytes="<<f.shape_bytes
                 <<" shape_hits="<<f.shape_hits<<" shape_misses="<<f.shape_misses<<"\n";
    }
    gfx::close(canvas);ui::close(tree);if(font)gfx::font::close(font);
}
