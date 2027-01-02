// Compare static UI idle loops under SDL's dummy driver (no real display).
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include "raven/graphics/ui.hpp"
#include <chrono>
#include <ctime>
#include <cstdlib>
#include <iostream>
#include <thread>
namespace gfx=raven::graphics;namespace ui=gfx::ui;
int main(int argc,char** argv){
    const int seconds=argc>1?std::atoi(argv[1]):30;
    if(seconds<1||seconds>120)return 1;
    auto window=gfx::open_window("UI idle comparison",400,36);
    if(std::string(SDL_GetCurrentVideoDriver())!="dummy"){gfx::close(window);return 2;}
    auto t=ui::create({ui::Direction::Row,0,0,0,0,0});
    auto id=ui::add(t,0,{ui::Direction::Leaf,0,0,1,0,0});
    ui::widget(t,id,{ui::WidgetKind::TextField,"Raven idle",true,false});
    ui::layout(t,400,36);gfx::ordered_ui_input(window,true);gfx::text_input(window,true);
    gfx::poll(window);ui::render(t,window);gfx::present(window);ui::poll_window(t,window);ui::render(t,window);
    using Clock=std::chrono::steady_clock;
    for(bool wait:{false,true}){
        const auto start=Clock::now(),deadline=start+std::chrono::seconds(seconds);
        const auto cpu_start=std::clock();std::size_t iterations=0,repaints=0;
        while(Clock::now()<deadline){
            auto result=wait?ui::wait_window(t,window,250):ui::poll_window(t,window);
            if(result.quit)return 3;
            if(ui::render(t,window,false)||result.exposed){gfx::present(window);++repaints;}
            if(!wait)std::this_thread::sleep_for(std::chrono::milliseconds(1));
            ++iterations;
        }
        const double wall=std::chrono::duration<double>(Clock::now()-start).count();
        const double cpu=1000.0*static_cast<double>(std::clock()-cpu_start)/CLOCKS_PER_SEC;
        std::cout<<(wait?"wait":"poll+sleep")<<" wall_s="<<wall<<" process_cpu_ms="<<cpu
                 <<" iterations="<<iterations<<" presents="<<repaints<<"\n";
    }
    ui::close(t);gfx::close(window);
}
