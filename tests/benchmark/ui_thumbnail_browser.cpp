#include "raven/graphics/ui.hpp"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace gfx=raven::graphics;
namespace ui=gfx::ui;
using Clock=std::chrono::steady_clock;
constexpr int width=640,height=360,thumbnail_count=1000,tile_w=32,tile_h=24;
struct Browser {ui::TreeHandle tree;ui::NodeId list;gfx::Handle frame;};
void check(bool ok){if(!ok)throw std::runtime_error("thumbnail browser benchmark mismatch");}

Browser make_browser(gfx::Handle atlas,gfx::Handle preview) {
    using D=ui::Direction;using K=ui::WidgetKind;
    const auto t=ui::create({D::Row,0,0,0,0,0});
    const auto list=ui::add(t,0,{D::Column,220,0,0,0,2});
    const auto details=ui::add(t,0,{D::Column,0,0,1,0,0});
    ui::scrollable(t,list,true);ui::scrollbar(t,list,true);
    for(int i=0;i<thumbnail_count;++i){
        auto row=ui::add(t,list,{D::Leaf,0,32,0,0,0});
        ui::widget(t,row,{K::Image,"",true,false});
        ui::image_region(t,row,atlas,{(i%32)*tile_w,(i/32)*tile_h,tile_w,tile_h},gfx::UiImageFit::Contain,255);
    }
    auto live=ui::add(t,details,{D::Leaf,0,120,0,0,0});
    ui::widget(t,live,{K::Image,"",true,false});
    ui::image(t,live,preview,gfx::UiImageFit::Stretch,255);
    ui::layout(t,width,height);ui::damage_repaint(t,true);
    return {t,list,gfx::canvas(width,height)};
}
void compare_frames(const Browser& actual,const Browser& reference){
    for(int y=0;y<height;++y)for(int x=0;x<width;++x)
        check(gfx::get_pixel(actual.frame,x,y)==gfx::get_pixel(reference.frame,x,y));
}
double p95(std::vector<double>& values){
    std::sort(values.begin(),values.end());
    return values[(values.size()*95+99)/100-1];
}
template<class Step> void measure(const char* label,const Browser& b,int samples,Step step){
    std::vector<double> elapsed;elapsed.reserve(samples);
    const auto before=ui::stats(b.tree);
    for(int i=0;i<samples;++i){
        const auto time=Clock::now();step(i);
        elapsed.push_back(std::chrono::duration<double,std::milli>(Clock::now()-time).count());
    }
    const auto after=ui::stats(b.tree);
    std::cout<<label<<": p95 "<<p95(elapsed)<<" ms, "<<(after.paint_pixels-before.paint_pixels)
             <<" repaint pixels, "<<(after.paint_passes-before.paint_passes)<<" painted frames\n";
}
int main(){
    auto atlas=gfx::canvas(32*tile_w,32*tile_h),preview=gfx::canvas(80,60);
    for(int i=0;i<thumbnail_count;++i)
        gfx::rectangle(atlas,(i%32)*tile_w,(i/32)*tile_h,tile_w,tile_h,
            {static_cast<std::uint8_t>(i*17),static_cast<std::uint8_t>(i*31),static_cast<std::uint8_t>(i*47)});
    gfx::clear(preview,{20,30,40});
    auto actual=make_browser(atlas,preview),reference=make_browser(atlas,preview);
    ui::render(actual.tree,actual.frame);ui::render(reference.tree,reference.frame,true);
    compare_frames(actual,reference);
    for(int i=1;i<=12;++i){
        const int offset=i*71;
        ui::set_scroll(actual.tree,actual.list,offset);ui::set_scroll(reference.tree,reference.list,offset);
        gfx::clear(preview,{static_cast<std::uint8_t>(i*11),50,60});
        ui::render(actual.tree,actual.frame);ui::render(reference.tree,reference.frame,true);
        compare_frames(actual,reference);
    }
    ui::set_scroll(actual.tree,actual.list,0);ui::render(actual.tree,actual.frame);
    measure("Idle cached calls",actual,1000,[&](int){check(!ui::render(actual.tree,actual.frame));});
    measure("Scripted scroll",actual,200,[&](int i){
        check(ui::set_scroll(actual.tree,actual.list,(i+1)*17));check(ui::render(actual.tree,actual.frame));});
    // Isolate offset-only geometry from software rasterization. Render the
    // final dirty state outside the timed loop so preview-only stays separate.
    measure("Offset-only layout",actual,2000,[&](int i){
        check(ui::set_scroll(actual.tree,actual.list,(i%1000+1)*17));});
    check(ui::render(actual.tree,actual.frame));
    measure("Preview-only update",actual,200,[&](int i){
        gfx::clear(preview,{static_cast<std::uint8_t>(i),42,90});check(ui::render(actual.tree,actual.frame));});
    const auto s=ui::stats(actual.tree);const auto resources=gfx::canvas_resources();
    std::cout<<"Exact full-redraw reference: 13 frames; "<<s.images<<" bound images, "
             <<resources.count<<" canvases (including reference framebuffer), "<<resources.pixel_bytes
             <<" canvas pixel bytes, "<<s.image_capacity_bytes+s.image_paint_capacity_bytes<<" reserved image metadata bytes\n";
    ui::close(actual.tree);ui::close(reference.tree);gfx::close(actual.frame);gfx::close(reference.frame);gfx::close(atlas);gfx::close(preview);
}
