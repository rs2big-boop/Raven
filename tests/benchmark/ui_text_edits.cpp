#include "raven/graphics/ui.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <vector>

namespace gfx=raven::graphics;
namespace ui=gfx::ui;
using Clock=std::chrono::steady_clock;
int main(){
    auto tree=ui::create({ui::Direction::Row,0,0,0,0,0});
    auto field=ui::add(tree,0,{ui::Direction::Leaf,0,0,1,0,0});
    ui::layout(tree,400,32);
    const auto run=[&](std::string text,const char* name){
        ui::widget(tree,field,{ui::WidgetKind::TextField,text,true,false});
        // Explicitly focus the single field; leave the cursor at its end.
        ui::dispatch(tree,{0,0,5,5,true},0,false);
        const std::array edits{gfx::TextEdit{gfx::EditAction::Left,""},gfx::TextEdit{gfx::EditAction::Right,""}};
        std::vector<double> times;
        for(int sample=0;sample<8;++sample){
            auto start=Clock::now();
            for(int n=0;n<100000;++n)if(!ui::edit(tree,edits))std::terminate();
            auto elapsed=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
            if(sample)times.push_back(elapsed);
        }
        if(ui::value(tree,field)!=text)std::terminate();
        std::sort(times.begin(),times.end());
        std::cout<<name<<" bytes="<<text.size()<<" median_100000_left_right_ms="<<times[3]<<"\n";
    };
    run(std::string(240,'a'),"ascii");
    std::string marked;for(int i=0;i<60;++i)marked+="\xd7\xa9\xd6\xb8";
    run(marked,"hebrew_marked");
    ui::close(tree);
}
