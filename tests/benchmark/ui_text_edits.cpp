#include "raven/graphics/ui.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <vector>

namespace gfx=raven::graphics;
namespace ui=gfx::ui;
using Clock=std::chrono::steady_clock;
int main(int argc,char** argv){
    auto tree=ui::create({ui::Direction::Row,0,0,0,0,0});
    auto field=ui::add(tree,0,{ui::Direction::Leaf,0,0,1,0,0});
    ui::layout(tree,400,32);
    const auto run=[&](std::string text,const char* name,bool visual=false){
        ui::widget(tree,field,{ui::WidgetKind::TextField,text,true,false});
        // Explicitly focus the single field; leave the cursor at its end.
        ui::dispatch(tree,{0,0,5,5,true},0,false);
        if(visual)ui::edit(tree,std::array{gfx::TextEdit{gfx::EditAction::Home,""}});
        const auto before=ui::caret(tree,field);
        const std::array edits{gfx::TextEdit{visual?gfx::EditAction::VisualLeft:gfx::EditAction::Left,""},
                               gfx::TextEdit{visual?gfx::EditAction::VisualRight:gfx::EditAction::Right,""}};
        std::vector<double> times;
        for(int sample=0;sample<8;++sample){
            auto start=Clock::now();
            for(int n=0;n<100000;++n)if(!ui::edit(tree,edits))std::terminate();
            auto elapsed=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
            if(sample)times.push_back(elapsed);
        }
        const auto after=ui::caret(tree,field);
        if(ui::value(tree,field)!=text||before.byte!=after.byte||before.x!=after.x||before.trailing!=after.trailing)std::terminate();
        std::sort(times.begin(),times.end());
        std::cout<<name<<" bytes="<<text.size()<<" median_100000_left_right_ms="<<times[3]<<"\n";
    };
    const auto drag_bench=[&](std::string text,const char* name,gfx::font::Handle font=0){
        auto t=ui::create({ui::Direction::Row,0,0,0,0,0});
        auto id=ui::add(t,0,{ui::Direction::Leaf,0,0,1,0,0});
        ui::widget(t,id,{ui::WidgetKind::TextField,text,true,false});
        ui::layout(t,3200,40);ui::pointer_caret(t,true);if(font)ui::set_font(t,font);
        const int width=font?gfx::font::measure(font,text).width:static_cast<int>(text.size())*12;
        const int left=8+width/4,right=8+3*width/4;
        using A=gfx::UiAction;
        const std::array press{gfx::UiInputEvent{A::Press,8,10}};
        const std::array move_left{gfx::UiInputEvent{A::PointerMove,left,10}};
        const std::array move_right{gfx::UiInputEvent{A::PointerMove,right,10}};
        ui::dispatch_events(t,8,10,press);
        std::vector<double> times;
        for(int sample=0;sample<8;++sample){
            auto start=Clock::now();
            for(int n=0;n<100000;++n){
                const bool forward=(n%2)==0;
                ui::dispatch_events(t,forward?right:left,10,forward?move_right:move_left);
            }
            const auto elapsed=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
            if(sample)times.push_back(elapsed);
        }
        const auto range=ui::selection(t,id);
        if(range.begin>=range.end||ui::value(t,id)!=text)std::terminate();
        std::sort(times.begin(),times.end());
        std::cout<<name<<" median_100000_drag_dispatch_ms="<<times[3]<<" range="<<range.begin<<","<<range.end<<"\n";
        ui::close(t);
    };
    run(std::string(240,'a'),"ascii");
    drag_bench(std::string(240,'a'),"ascii_drag");
    std::string marked;for(int i=0;i<60;++i)marked+="\xd7\xa9\xd6\xb8";
    run(marked,"hebrew_marked");
    if(argc>1){
        if(!gfx::font::shaping_available())return 3;
        auto font=gfx::font::load_shaped(argv[1],16);ui::set_font(tree,font);
        run(marked,"hebrew_visual",true);
        drag_bench(marked,"hebrew_drag",font);
        const int width=gfx::font::measure(font,marked).width;
        std::vector<double> hits;std::size_t sum=0;
        for(int sample=0;sample<8;++sample){
            const auto start=Clock::now();
            for(int n=0;n<100000;++n)sum+=gfx::font::hit_visual(font,marked,(n*37)%(width+1)).byte;
            const auto elapsed=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
            if(sample)hits.push_back(elapsed);
        }
        std::sort(hits.begin(),hits.end());
        std::cout<<"hebrew_pointer median_100000_hits_ms="<<hits[3]<<" checksum="<<sum<<"\n";
        // Measure cached visual selection geometry separately from UI/SDL.
        std::array<gfx::font::SelectionSpan,256> spans;
        std::vector<double> selection_times;std::size_t span_sum=0;
        for(int sample=0;sample<8;++sample){
            const auto start=Clock::now();
            for(int n=0;n<10000;++n){
                const auto begin=static_cast<std::size_t>((n%30)*4);
                auto count=gfx::font::selection_spans(font,marked,begin,marked.size()-begin,spans);
                if(count!=1||spans[0].begin>=spans[0].end)std::terminate();
                span_sum+=static_cast<std::size_t>(spans[0].end-spans[0].begin);
            }
            const auto elapsed=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
            if(sample)selection_times.push_back(elapsed);
        }
        std::sort(selection_times.begin(),selection_times.end());
        std::cout<<"hebrew_selection median_10000_spans_ms="<<selection_times[3]<<" checksum="<<span_sum<<"\n";
        auto canvas=gfx::canvas(400,32);ui::edit(tree,std::array{gfx::TextEdit{gfx::EditAction::SelectAll,""}});
        ui::render(tree,canvas);const auto memory=ui::stats(tree);
        std::cout<<"one_widget_capacity_bytes="<<memory.widget_capacity_bytes<<" paint_capacity_bytes="<<memory.paint_capacity_bytes<<"\n";
        gfx::close(canvas);
        const auto s=gfx::font::stats(font);
        std::cout<<"shape_cache_bytes="<<s.shape_bytes<<" shape_hits="<<s.shape_hits<<" shape_misses="<<s.shape_misses<<"\n";
        ui::set_font(tree,0);gfx::font::close(font);
    }
    ui::close(tree);
}
