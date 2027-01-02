// Test-only bridge: SDL2-compat does not accept synthetic SDL2 text-input
// events. Inject the native SDL3 event instead, so compat's real SDL2 ABI
// conversion still runs. Keep SDL3 declarations in their own translation unit
// and resolve symbols from its exact loaded library, never link conflicting
// SDL2/SDL3 symbol names into one call site.
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_version.h>
#include <cstdlib>
#include <cstdint>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <string>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {
class Sdl3Injector {
#ifdef _WIN32
    HMODULE library=nullptr;
#else
    void* library=nullptr;
#endif
    template<class Fn> Fn lookup(const char* name) const {
#ifdef _WIN32
        return reinterpret_cast<Fn>(GetProcAddress(library,name));
#else
        return reinterpret_cast<Fn>(dlsym(library,name));
#endif
    }
public:
    decltype(&SDL_PushEvent) push=nullptr;
    decltype(&SDL_WasInit) was_init=nullptr;
    Sdl3Injector(){
        const char* path=std::getenv("RAVEN_TEST_SDL3_LIBRARY");
        if(!path||!*path)return;
#ifdef _WIN32
        library=LoadLibraryA(path);
#else
        library=dlopen(path,RTLD_NOW|RTLD_LOCAL);
#endif
        if(!library)return;
        const auto version=lookup<decltype(&SDL_GetVersion)>("SDL_GetVersion");
        if(!version||SDL_VERSIONNUM_MAJOR(version())!=3)return;
        push=lookup<decltype(push)>("SDL_PushEvent");
        was_init=lookup<decltype(was_init)>("SDL_WasInit");
    }
    ~Sdl3Injector(){
        if(!library)return;
#ifdef _WIN32
        FreeLibrary(library);
#else
        dlclose(library);
#endif
    }
};
Sdl3Injector& injector(){static Sdl3Injector api;return api;}
}
int raven_test_sdl3_push_text(std::uint32_t window,const char* value,bool editing,int start,int length){
    auto& api=injector();
    if(!api.push||!api.was_init||!(api.was_init(SDL_INIT_VIDEO)&SDL_INIT_VIDEO))return -1;
    // The event contains a pointer, not an inline SDL2 text array. Keep
    // copied strings stable for the lifetime of this bounded test process,
    // including events sent by the wait-window worker thread.
    static std::mutex mutex;
    static std::deque<std::string> payloads;
    std::lock_guard lock(mutex);
    if(payloads.size()>=65536)return -1;
    payloads.emplace_back(value);
    // SDL2-compat maps native editing text to its extended SDL2 struct only
    // when it is longer than the inline SDL2 32-byte buffer. The ABI test
    // deliberately exercises extended composition ownership (ignored text).
    if(editing&&payloads.back().size()<32)payloads.back().append(32-payloads.back().size(),' ');
    SDL_Event event{};
    if(editing){
        event.edit.type=SDL_EVENT_TEXT_EDITING;event.edit.windowID=window;
        event.edit.text=payloads.back().c_str();event.edit.start=start;event.edit.length=length;
    }else{
        event.text.type=SDL_EVENT_TEXT_INPUT;event.text.windowID=window;
        event.text.text=payloads.back().c_str();
    }
    return api.push(&event)?1:0;
}


int raven_test_sdl3_push_wheel(std::uint32_t window,std::uint32_t which,int x,int y,
                               float precise_x,float precise_y,std::uint32_t direction,int mouse_x,int mouse_y){
    auto& api=injector();
    if(!api.push||!api.was_init||!(api.was_init(SDL_INIT_VIDEO)&SDL_INIT_VIDEO))return -1;
    // The wrapper's SDL2->SDL3 synthetic wheel conversion copies the old
    // integer layout without populating SDL3 integer_x/integer_y. Pass real
    // SDL3 layout so the SDL3->SDL2 conversion returns the intended values.
    SDL_Event event{};event.wheel.type=SDL_EVENT_MOUSE_WHEEL;event.wheel.windowID=window;
    event.wheel.which=which;event.wheel.integer_x=x;event.wheel.integer_y=y;
    event.wheel.x=precise_x;event.wheel.y=precise_y;
    event.wheel.direction=static_cast<SDL_MouseWheelDirection>(direction);
    event.wheel.mouse_x=static_cast<float>(mouse_x);event.wheel.mouse_y=static_cast<float>(mouse_y);
    return api.push(&event)?1:0;
}
