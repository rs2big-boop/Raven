#include "raven/audio/device.hpp"
#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <utility>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif
namespace raven::audio {
namespace {
using Spec=detail::SdlAudioSpec;
constexpr std::uint32_t init_audio=0x10;
constexpr std::uint16_t signed16=std::endian::native==std::endian::little?0x8010:0x9010;
struct SdlAudio {
#ifdef _WIN32
    using Library=HMODULE;
#else
    using Library=void*;
#endif
    Library library=nullptr;
    int (*init)(std::uint32_t)=nullptr;
    void (*quit)(std::uint32_t)=nullptr;
    void (*ready)()=nullptr;
    const char* (*error)()=nullptr;
    std::uint32_t (*open_device)(const char*,int,const Spec*,Spec*,int)=nullptr;
    void (*close_device)(std::uint32_t)=nullptr;
    void (*pause)(std::uint32_t,int)=nullptr;
    int (*queue)(std::uint32_t,const void*,std::uint32_t)=nullptr;
    std::uint32_t (*queued)(std::uint32_t)=nullptr;
    void unload(){
        if(!library)return;
#ifdef _WIN32
        FreeLibrary(library);
#else
        dlclose(library);
#endif
        library=nullptr;
    }
    ~SdlAudio(){unload();}
    static Library load_library(const char* name){
#ifdef _WIN32
        return LoadLibraryA(name);
#else
        return dlopen(name,RTLD_NOW|RTLD_LOCAL);
#endif
    }
    template<class T> bool bind(T& fn,const char* name){
#ifdef _WIN32
        fn=reinterpret_cast<T>(GetProcAddress(library,name));
#else
        fn=reinterpret_cast<T>(dlsym(library,name));
#endif
        return fn!=nullptr;
    }
    bool load(){
        if(library)return true;
        const auto override=std::getenv("RAVEN_SDL2_LIBRARY");
#ifdef _WIN32
        const char* names[]={"SDL2.dll"};
#elif defined(__APPLE__)
        const char* names[]={"libSDL2-2.0.0.dylib","libSDL2.dylib","/opt/homebrew/lib/libSDL2.dylib","/usr/local/lib/libSDL2.dylib","/Library/Frameworks/SDL2.framework/SDL2"};
#else
        const char* names[]={"libSDL2-2.0.so.0","libSDL2.so"};
#endif
        if(override&&*override)library=load_library(override);
        else for(const auto name:names)if((library=load_library(name)))break;
        if(!library)return false;
        const bool ok=bind(init,"SDL_InitSubSystem")&&bind(quit,"SDL_QuitSubSystem")&&
            bind(ready,"SDL_SetMainReady")&&bind(error,"SDL_GetError")&&bind(open_device,"SDL_OpenAudioDevice")&&
            bind(close_device,"SDL_CloseAudioDevice")&&bind(pause,"SDL_PauseAudioDevice")&&
            bind(queue,"SDL_QueueAudio")&&bind(queued,"SDL_GetQueuedAudioSize");
        if(!ok)unload();
        return ok;
    }
    std::runtime_error failure(const char* action)const{
        return std::runtime_error(std::string(action)+": "+(error?error():"SDL2 unavailable"));
    }
};
struct Session {
    Mixer mixer;
    SdlAudio* sdl=nullptr;
    std::uint32_t device=0;
    bool started=false,idle_observed=false;
    std::chrono::steady_clock::time_point idle_since{};
    ~Session(){if(device)sdl->close_device(device);if(sdl)sdl->quit(init_audio);}
};
struct Registry {
    std::mutex mutex;
    SdlAudio sdl;
    std::unordered_map<Handle,std::unique_ptr<Session>> sessions;
    Handle next=1;
    Session& get(Handle h){
        auto it=sessions.find(h);if(it==sessions.end())throw std::runtime_error("Invalid audio mixer handle.");
        return *it->second;
    }
};
Registry& registry(){static Registry r;return r;}
std::size_t queued(const Session& s){return s.device?s.sdl->queued(s.device)/4u:0;}
}
bool device_available(){auto& r=registry();std::lock_guard lock(r.mutex);return r.sdl.load();}
Handle open(bool native){
    auto& r=registry();std::lock_guard lock(r.mutex);
    if(r.sessions.size()>=max_mixers||r.next>0x7fffffff)throw std::runtime_error("Audio mixer capacity exceeded.");
    auto s=std::make_unique<Session>();
    if(native){
        if(!r.sdl.load())throw std::runtime_error("SDL2 audio unavailable.");
        r.sdl.ready();
        if(r.sdl.init(init_audio)!=0)throw r.sdl.failure("SDL2 audio initialization failed");
        s->sdl=&r.sdl;
        Spec want{};want.freq=mixer_rate;want.format=signed16;want.channels=2;want.samples=512;
        Spec have{};
        s->device=r.sdl.open_device(nullptr,0,&want,&have,0);
        if(!s->device)throw r.sdl.failure("Audio device open failed");
        if(have.freq!=want.freq||have.format!=want.format||have.channels!=want.channels)
            throw std::runtime_error("SDL2 device returned an unexpected audio format.");
    }
    const auto id=r.next++;r.sessions.emplace(id,std::move(s));return id;
}
bool is_native(Handle h){auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).device!=0;}
void close(Handle h){
    auto& r=registry();std::lock_guard lock(r.mutex);
    if(!r.sessions.erase(h))throw std::runtime_error("Invalid audio mixer handle.");
}
Handle add_clip(Handle h,Clip clip){auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).mixer.add(std::move(clip));}
void remove_clip(Handle h,Handle c){auto& r=registry();std::lock_guard lock(r.mutex);r.get(h).mixer.remove(c);}
Handle play(Handle h,Handle c,int g,int p,bool loop){auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).mixer.play(c,g,p,loop);}
bool stop(Handle h,Handle v){auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).mixer.stop(v);}
bool playing(Handle h,Handle v){auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).mixer.playing(v);}
std::vector<std::int16_t> render(Handle h,std::size_t frames){
    if(frames>max_mix_frames)throw std::runtime_error("Audio mix frame capacity exceeded.");
    auto& r=registry();std::lock_guard lock(r.mutex);auto& s=r.get(h);
    if(s.device)throw std::runtime_error("Offline rendering requires a headless audio mixer.");
    std::vector<std::int16_t> pcm(frames*2);s.mixer.mix(pcm);return pcm;
}
std::size_t pump(Handle h){
    auto& r=registry();std::lock_guard lock(r.mutex);auto& s=r.get(h);
    if(!s.device)throw std::runtime_error("Audio pump requires a native audio mixer.");
    const auto before=queued(s);
    if(!s.mixer.stats().voices){
        // Let the backend finish its own buffered tail before pausing the
        // device. A game that keeps pumping while idle then avoids waking
        // the SDL audio thread continuously.
        if(s.started&&before==0){
            const auto now=std::chrono::steady_clock::now();
            if(!s.idle_observed){s.idle_since=now;s.idle_observed=true;}
            else if(now-s.idle_since>=std::chrono::milliseconds(100)){
                s.sdl->pause(s.device,1);s.started=false;s.idle_observed=false;
            }
        }else s.idle_observed=false;
        return 0;
    }
    s.idle_observed=false;
    if(before>=device_queue_frames)return 0;
    const auto frames=device_queue_frames-before;
    std::array<std::int16_t,device_queue_frames*2> pcm;
    s.mixer.mix(std::span(pcm.data(),frames*2));
    if(s.sdl->queue(s.device,pcm.data(),static_cast<std::uint32_t>(frames*4))!=0)
        throw s.sdl->failure("SDL2 audio queue failed");
    if(!s.started){s.sdl->pause(s.device,0);s.started=true;}
    return frames;
}
DeviceStats stats(Handle h){auto& r=registry();std::lock_guard lock(r.mutex);auto& s=r.get(h);return {s.mixer.stats(),s.device!=0,s.started,queued(s)};}
}
