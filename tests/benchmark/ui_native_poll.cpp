// Synthetic SDL dummy-driver event batches through Raven's actual builtins.
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include "raven/graphics/ui.hpp"
#include "raven/interpreter.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <vector>
namespace gfx=raven::graphics;namespace ui=gfx::ui;
int main(){
    const auto window=gfx::open_window("UI poll benchmark",400,36);
    if(std::string(SDL_GetCurrentVideoDriver())!="dummy"){gfx::close(window);return 2;}
    auto t=ui::create({ui::Direction::Row,0,0,0,0,0});
    auto id=ui::add(t,0,{ui::Direction::Leaf,0,0,1,0,0});
    const std::string original(240,'a');
    ui::widget(t,id,{ui::WidgetKind::TextField,original,true,false});ui::layout(t,400,36);
    ui::dispatch(t,{},1,false);
    gfx::poll(window);gfx::ordered_ui_input(window,true);gfx::text_input(window,true);
    raven::Interpreter interp;
    auto get=[&](const char* name){return interp.globals()->get(raven::Token{raven::TokenType::Identifier,name,0,0}).as_callable();};
    auto raw=get("gfx_poll"),dispatch=get("gfx_ui_dispatch_events"),direct=get("gfx_ui_poll");
    const std::vector<raven::Value> poll_args{raven::Value(static_cast<double>(window))},
        direct_args{raven::Value(static_cast<double>(t)),raven::Value(static_cast<double>(window))};
    std::vector<double> old_times,new_times;
    for(int sample=0;sample<9;++sample){
        for(int route=0;route<2;++route){
            const bool fast=(sample+route)%2!=0;
            double elapsed=0;
            for(int batch=0;batch<1000;++batch){
                for(int n=0;n<128;++n){
                    SDL_Event e{};e.key.type=SDL_KEYDOWN;e.key.repeat=1;
                    e.key.keysym.scancode=n%2?SDL_SCANCODE_RIGHT:SDL_SCANCODE_LEFT;
                    if(SDL_PushEvent(&e)!=1)return 3;
                }
                const auto start=std::chrono::steady_clock::now();
                if(fast)direct->call(interp,direct_args);
                else{
                    auto input=raw->call(interp,poll_args);
                    dispatch->call(interp,{direct_args[0],std::move(input)});
                }
                elapsed+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
            }
            if(ui::value(t,id)!=original||ui::caret(t,id).byte!=240)return 4;
            if(sample)(fast?new_times:old_times).push_back(elapsed);
        }
    }
    std::sort(old_times.begin(),old_times.end());std::sort(new_times.begin(),new_times.end());
    auto median=[](const std::vector<double>& a){return (a[3]+a[4])/2;};
    std::cout<<"128000 SDL events/1000 polls, ms: raw="<<median(old_times)<<" direct="<<median(new_times)
             <<" speedup="<<median(old_times)/median(new_times)<<"\n";
    ui::close(t);gfx::close(window);
}
