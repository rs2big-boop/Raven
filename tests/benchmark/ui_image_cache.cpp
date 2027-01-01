#include "raven/graphics/ui.hpp"
#include <chrono>
#include <iostream>
namespace gfx=raven::graphics;namespace ui=gfx::ui;
int main(){
    auto t=ui::create({ui::Direction::Column,0,0,0,0,0});
    auto source=gfx::canvas(1,1),dst=gfx::canvas(64,1024);
    gfx::clear(source,{12,34,56});
    for(int i=0;i<1024;++i){
        auto n=ui::add(t,0,{ui::Direction::Leaf,0,1,0,0,0});
        ui::widget(t,n,{ui::WidgetKind::Image,"",true,false});
        ui::image(t,n,source,gfx::UiImageFit::Stretch,255);
    }
    ui::layout(t,64,1024);ui::damage_repaint(t,true);
    if(!ui::render(t,dst))return 1;
    auto start=std::chrono::steady_clock::now();
    for(int i=0;i<10000;++i)if(ui::render(t,dst))return 2;
    auto elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    for(int y=0;y<1024;++y)if(gfx::get_pixel(dst,0,y)!=gfx::Color{12,34,56})return 3;
    gfx::clear(source,{90,80,70});if(!ui::render(t,dst))return 4;
    for(int y=0;y<1024;++y)if(gfx::get_pixel(dst,63,y)!=gfx::Color{90,80,70})return 5;
    auto s=ui::stats(t);if(s.paint_hits!=10000||s.paint_passes!=2||s.images!=1024)return 6;
    std::cout<<s.images<<" images "<<s.paint_hits<<" cached calls "<<s.paint_passes<<" paints "<<s.image_capacity_bytes+s.image_paint_capacity_bytes<<" reserved image bytes "<<elapsed<<" ms\n";
    ui::close(t);gfx::close(source);gfx::close(dst);
}
