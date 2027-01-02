#include "raven/value.hpp"
#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>
using raven::Value;using Array=std::vector<Value>;using Clock=std::chrono::steady_clock;
static uint64_t hash(const std::string& s){uint64_t h=14695981039346656037ull;for(unsigned char c:s){h^=c;h*=1099511628211ull;}return h;}
int main(){
    auto a=std::make_shared<Array>(),b=std::make_shared<Array>();a->reserve(100000);b->reserve(100000);
    for(int i=0;i<100000;++i){a->emplace_back(i);b->emplace_back(i);}Value va(a),vb(b);
    for(const auto mode:{0,1,2}){
        uint64_t digest=0;std::size_t bytes=0;const int samples=mode==0?20:(mode==1?200:60);
        constexpr int depth=1500;std::vector<std::shared_ptr<Array>> deep;deep.reserve(depth);
        if(mode==2){for(int i=0;i<depth;++i){deep.push_back(std::make_shared<Array>());if(i)deep[i-1]->emplace_back(deep[i]);}deep.back()->emplace_back(42);}
        Value root=mode==2?Value(deep.front()):va;
        const auto t=Clock::now();for(int i=0;i<samples;++i){if(mode==1){digest+=static_cast<uint64_t>(va==vb);}else{const auto text=root.to_string();bytes+=text.size();digest+=hash(text);}}
        std::cout<<(mode==0?"flat display":mode==1?"flat equality":"1500 depth display")<<", "<<samples<<" ops, "<<bytes<<" bytes, digest "<<digest<<", "<<std::chrono::duration<double,std::milli>(Clock::now()-t).count()<<" ms\n";
        for(auto& item:deep)item->clear();
    }
}
