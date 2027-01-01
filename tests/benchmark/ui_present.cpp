// SDL dummy software presentation benchmark, compares identical widget edits.
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include "raven/graphics/ui.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <vector>
namespace g=raven::graphics;namespace u=g::ui;
int main(){
 auto window=g::open_window("Raven partial upload benchmark",1024,768);
 if(std::string(SDL_GetCurrentVideoDriver())!="dummy"){g::close(window);return 2;}
 auto tree=u::create({u::Direction::Column,0,0,0,4,2});u::NodeId changed=u::no_node;
 for(int y=0;y<16;++y){auto row=u::add(tree,0,{u::Direction::Row,0,0,1,0,2});
 for(int x=0;x<16;++x){auto id=u::add(tree,row,{u::Direction::Leaf,0,0,1,0,0});
 u::widget(tree,id,{u::WidgetKind::Button,"OK",true,false});if(x==7&&y==7)changed=id;}}
 u::layout(tree,1024,768);
 std::vector<double> full,partial;std::uint64_t pixels_full=0,pixels_partial=0;
 for(int sample=0;sample<8;++sample)for(int route=0;route<2;++route){
  const bool damage=(sample+route)%2!=0;u::damage_repaint(tree,damage);
  u::widget(tree,changed,{u::WidgetKind::Button,"OK",true,false});u::render(tree,window,true);g::present(window);
  const auto before=g::present_stats(window);
  auto start=std::chrono::steady_clock::now();
  for(int n=0;n<100;++n){u::widget(tree,changed,{u::WidgetKind::Button,n%2?"OK":"GO",true,false});u::render(tree,window);g::present(window);}
  double elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
  const auto after=g::present_stats(window);const auto transferred=after.uploaded_pixels-before.uploaded_pixels;
  if(damage){if(after.partial_uploads-before.partial_uploads!=100)return 3;pixels_partial=transferred;}
  else{if(after.full_uploads-before.full_uploads!=100)return 4;pixels_full=transferred;}
  if(sample)(damage?partial:full).push_back(elapsed);
 }
 std::sort(full.begin(),full.end());std::sort(partial.begin(),partial.end());
 std::cout<<"100 single-widget present frames full_ms="<<full[3]<<" partial_ms="<<partial[3]
          <<" full_bytes="<<pixels_full*4<<" partial_bytes="<<pixels_partial*4<<"\n";
 u::close(tree);g::close(window);
}
