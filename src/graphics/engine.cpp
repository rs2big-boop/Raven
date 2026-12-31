#include "raven/graphics/engine.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace raven::graphics {
namespace {
// SDL2 public ABI subset. Window/renderer/texture are opaque; input uses
// state APIs instead of relying on the platform-specific SDL_Event layout.
struct SDL_Window;
struct SDL_Renderer;
struct SDL_Texture;
using Uint32 = std::uint32_t;
using Uint8 = std::uint8_t;
constexpr Uint32 SDL_INIT_VIDEO = 0x20;
constexpr Uint32 SDL_WINDOW_SHOWN = 0x4;
constexpr int SDL_WINDOWPOS_CENTERED = 0x2fff0000;
constexpr Uint32 SDL_RENDERER_SOFTWARE = 0x1;
constexpr Uint32 SDL_RENDERER_ACCELERATED = 0x2;
constexpr Uint32 SDL_RENDERER_PRESENTVSYNC = 0x4;
constexpr int SDL_TEXTUREACCESS_STREAMING = 1;
constexpr Uint32 SDL_QUIT_EVENT = 0x100;
// SDL_PIXELFORMAT_RGBA32: byte order R,G,B,A on both endian architectures.
constexpr Uint32 SDL_RGBA8888 = 0x16462004;
constexpr Uint32 SDL_ABGR8888 = 0x16762004;
Uint32 rgba32() {
    const std::uint16_t value = 1;
    return *reinterpret_cast<const Uint8*>(&value) ? SDL_ABGR8888 : SDL_RGBA8888;
}
const auto main_thread = std::this_thread::get_id();

class Sdl {
public:
#ifdef _WIN32
    using Library = HMODULE;
#else
    using Library = void*;
#endif
    Library library = nullptr;
    void (*set_main_ready)() = nullptr;
    int (*init)(Uint32) = nullptr;
    void (*quit)(Uint32) = nullptr;
    const char* (*error)() = nullptr;
    SDL_Window* (*create_window)(const char*, int, int, int, int, Uint32) = nullptr;
    void (*destroy_window)(SDL_Window*) = nullptr;
    SDL_Renderer* (*create_renderer)(SDL_Window*, int, Uint32) = nullptr;
    void (*destroy_renderer)(SDL_Renderer*) = nullptr;
    SDL_Texture* (*create_texture)(SDL_Renderer*, Uint32, int, int, int) = nullptr;
    void (*destroy_texture)(SDL_Texture*) = nullptr;
    int (*update_texture)(SDL_Texture*, const void*, const void*, int) = nullptr;
    int (*render_clear)(SDL_Renderer*) = nullptr;
    int (*render_copy)(SDL_Renderer*, SDL_Texture*, const void*, const void*) = nullptr;
    void (*render_present)(SDL_Renderer*) = nullptr;
    void (*pump_events)() = nullptr;
    int (*has_event)(Uint32) = nullptr;
    void (*flush_events)(Uint32, Uint32) = nullptr;
    const Uint8* (*keyboard)(int*) = nullptr;
    int (*scancode_from_name)(const char*) = nullptr;
    Uint32 (*mouse)(int*, int*) = nullptr;

    ~Sdl() { unload(); }
    bool load() {
        if (library) return true;
        const char* override = std::getenv("RAVEN_SDL2_LIBRARY");
#ifdef _WIN32
        const char* names[] = {"SDL2.dll"};
#elif defined(__APPLE__)
        const char* names[] = {"libSDL2-2.0.0.dylib", "libSDL2.dylib", "/opt/homebrew/lib/libSDL2.dylib",
                               "/usr/local/lib/libSDL2.dylib", "/Library/Frameworks/SDL2.framework/SDL2"};
#else
        const char* names[] = {"libSDL2-2.0.so.0", "libSDL2.so"};
#endif
        if (override && *override) library = open(override);
        else for (const auto* name : names) if ((library = open(name))) break;
        if (!library) return false;
        const bool ok =
            bind(set_main_ready, "SDL_SetMainReady") &&
            bind(init, "SDL_InitSubSystem") && bind(quit, "SDL_QuitSubSystem") &&
            bind(error, "SDL_GetError") && bind(create_window, "SDL_CreateWindow") &&
            bind(destroy_window, "SDL_DestroyWindow") && bind(create_renderer, "SDL_CreateRenderer") &&
            bind(destroy_renderer, "SDL_DestroyRenderer") && bind(create_texture, "SDL_CreateTexture") &&
            bind(destroy_texture, "SDL_DestroyTexture") && bind(update_texture, "SDL_UpdateTexture") &&
            bind(render_clear, "SDL_RenderClear") && bind(render_copy, "SDL_RenderCopy") &&
            bind(render_present, "SDL_RenderPresent") && bind(pump_events, "SDL_PumpEvents") &&
            bind(has_event, "SDL_HasEvent") && bind(flush_events, "SDL_FlushEvents") &&
            bind(keyboard, "SDL_GetKeyboardState") && bind(scancode_from_name, "SDL_GetScancodeFromName") &&
            bind(mouse, "SDL_GetMouseState");
        if (!ok) unload();
        return ok;
    }
    std::runtime_error failure(const char* action) const {
        return std::runtime_error(std::string(action) + ": " + (error ? error() : "SDL2 unavailable"));
    }
private:
    static Library open(const char* name) {
#ifdef _WIN32
        return LoadLibraryA(name);
#else
        return dlopen(name, RTLD_NOW | RTLD_LOCAL);
#endif
    }
    template<class T> bool bind(T& fn, const char* name) {
#ifdef _WIN32
        fn = reinterpret_cast<T>(GetProcAddress(library, name));
#else
        fn = reinterpret_cast<T>(dlsym(library, name));
#endif
        return fn != nullptr;
    }
    void unload() {
        if (!library) return;
#ifdef _WIN32
        FreeLibrary(library);
#else
        dlclose(library);
#endif
        library = nullptr;
    }
};

struct Canvas {
    int width, height;
    std::vector<Color> pixels;
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    SDL_Texture* texture = nullptr;
    bool quit = false;
    Canvas(int w, int h) : width(w), height(h),
        pixels(static_cast<std::size_t>(w) * h, Color{0,0,0,255}) {}
    void require_owner() const {
        if (window && std::this_thread::get_id() != main_thread)
            throw std::runtime_error("Window operations must run on Raven's main thread.");
    }
    void set(int x, int y, Color c) {
        if (x >= 0 && y >= 0 && x < width && y < height)
            pixels[static_cast<std::size_t>(y) * width + x] = c;
    }
};
static_assert(sizeof(Color) == 4, "RGBA pixels must occupy four bytes");

class Engine {
public:
    std::mutex mutex;
    Sdl sdl;
    std::unordered_map<Handle, Canvas> canvases;
    Handle next = 1;
    std::size_t total_pixels = 0;
    bool video = false;
    bool window_exists = false;

    ~Engine() {
        for (auto& [_, c] : canvases) destroy(c);
    }

    Handle create(int w, int h) {
        if (w <= 0 || h <= 0 || w > 4096 || h > 4096)
            throw std::runtime_error("Graphics dimensions must be between 1 and 4096.");
        const auto count = static_cast<std::size_t>(w) * h;
        if (canvases.size() >= 64 || total_pixels + count > 32u * 1024u * 1024u)
            throw std::runtime_error("Graphics canvas capacity exceeded.");
        if (next == 0 || next > static_cast<Handle>(std::numeric_limits<int>::max()))
            throw std::runtime_error("Graphics handle space exhausted.");
        const auto handle = next++;
        canvases.try_emplace(handle, w, h);
        total_pixels += count;
        return handle;
    }
    Canvas& get(Handle handle) {
        auto it = canvases.find(handle);
        if (it == canvases.end()) throw std::runtime_error("Invalid or closed graphics handle.");
        it->second.require_owner();
        return it->second;
    }
    void destroy(Canvas& c) {
        if (c.texture) sdl.destroy_texture(c.texture);
        if (c.renderer) sdl.destroy_renderer(c.renderer);
        if (c.window) {
            sdl.destroy_window(c.window);
            window_exists = false;
        }
        c.texture = nullptr; c.renderer = nullptr; c.window = nullptr;
        if (video && !window_exists) { sdl.quit(SDL_INIT_VIDEO); video = false; }
    }
};
Engine& engine() { static Engine e; return e; }

// Liang-Barsky clipping prevents large coordinates from causing huge loops.
bool clip(double& x0, double& y0, double& x1, double& y1, int w, int h) {
    const double dx = x1-x0, dy = y1-y0;
    double lo=0, hi=1;
    auto edge = [&](double p, double q) {
        if (p == 0) return q >= 0;
        const double r = q/p;
        if (p < 0) lo=std::max(lo,r); else hi=std::min(hi,r);
        return lo<=hi;
    };
    if (!edge(-dx,x0) || !edge(dx,w-1-x0) || !edge(-dy,y0) || !edge(dy,h-1-y0)) return false;
    const double ax=x0, ay=y0;
    x0=ax+lo*dx; y0=ay+lo*dy; x1=ax+hi*dx; y1=ay+hi*dy;
    return true;
}
} // namespace

bool window_available() { auto& e=engine(); std::lock_guard lock(e.mutex); return e.sdl.load(); }
Handle canvas(int w,int h) { auto& e=engine(); std::lock_guard lock(e.mutex); return e.create(w,h); }
Handle open_window(const std::string& title,int w,int h) {
    auto& e=engine(); std::lock_guard lock(e.mutex);
    if (std::this_thread::get_id()!=main_thread) throw std::runtime_error("Create a window on Raven's main thread.");
    if (e.window_exists) throw std::runtime_error("Only one window is supported by this graphics version.");
    if (!e.sdl.load()) throw std::runtime_error("SDL2 is unavailable. Install SDL2 or set RAVEN_SDL2_LIBRARY.");
    auto id=e.create(w,h);
    auto& c=e.get(id);
    try {
        e.sdl.set_main_ready();
        if (e.sdl.init(SDL_INIT_VIDEO)!=0) throw e.sdl.failure("SDL2 video initialization failed");
        e.video=true;
        c.window=e.sdl.create_window(title.c_str(),SDL_WINDOWPOS_CENTERED,SDL_WINDOWPOS_CENTERED,w,h,SDL_WINDOW_SHOWN);
        if (!c.window) throw e.sdl.failure("SDL2 window creation failed");
        e.window_exists=true;
        c.renderer=e.sdl.create_renderer(c.window,-1,SDL_RENDERER_ACCELERATED|SDL_RENDERER_PRESENTVSYNC);
        if (!c.renderer) c.renderer=e.sdl.create_renderer(c.window,-1,SDL_RENDERER_SOFTWARE);
        if (!c.renderer) throw e.sdl.failure("SDL2 renderer creation failed");
        c.texture=e.sdl.create_texture(c.renderer,rgba32(),SDL_TEXTUREACCESS_STREAMING,w,h);
        if (!c.texture) throw e.sdl.failure("SDL2 texture creation failed");
        return id;
    } catch (...) {
        e.destroy(c); e.total_pixels-=c.pixels.size(); e.canvases.erase(id); throw;
    }
}
void close(Handle id) {
    auto& e=engine(); std::lock_guard lock(e.mutex); auto& c=e.get(id);
    e.destroy(c); e.total_pixels-=c.pixels.size(); e.canvases.erase(id);
}
void clear(Handle id,Color color) {
    auto& e=engine(); std::lock_guard lock(e.mutex); auto& c=e.get(id); std::fill(c.pixels.begin(),c.pixels.end(),color);
}
void pixel(Handle id,int x,int y,Color color) {
    auto& e=engine(); std::lock_guard lock(e.mutex); e.get(id).set(x,y,color);
}
Color get_pixel(Handle id,int x,int y) {
    auto& e=engine(); std::lock_guard lock(e.mutex); auto& c=e.get(id);
    if (x<0||y<0||x>=c.width||y>=c.height) throw std::runtime_error("Pixel is outside canvas.");
    return c.pixels[static_cast<std::size_t>(y)*c.width+x];
}
void rectangle(Handle id,int x,int y,int w,int h,Color color) {
    auto& e=engine(); std::lock_guard lock(e.mutex); auto& c=e.get(id);
    if(w<0||h<0) throw std::runtime_error("Rectangle dimensions must be nonnegative.");
    const int x0=std::max(x,0), y0=std::max(y,0);
    const auto x1=std::min<std::int64_t>(c.width,static_cast<std::int64_t>(x)+w);
    const auto y1=std::min<std::int64_t>(c.height,static_cast<std::int64_t>(y)+h);
    if(x0>=x1||y0>=y1)return;
    for(int yy=y0;yy<y1;++yy) {
        auto first=c.pixels.begin()+static_cast<std::size_t>(yy)*c.width+x0;
        std::fill(first,first+(x1-x0),color);
    }
}
void line(Handle id,int ax,int ay,int bx,int by,Color color) {
    auto& e=engine(); std::lock_guard lock(e.mutex); auto& c=e.get(id);
    double x0=ax,y0=ay,x1=bx,y1=by;
    if(!clip(x0,y0,x1,y1,c.width,c.height))return;
    int x=std::clamp(static_cast<int>(std::lround(x0)),0,c.width-1);
    int y=std::clamp(static_cast<int>(std::lround(y0)),0,c.height-1);
    const int end_x=std::clamp(static_cast<int>(std::lround(x1)),0,c.width-1);
    const int end_y=std::clamp(static_cast<int>(std::lround(y1)),0,c.height-1);
    const int dx=std::abs(end_x-x),dy=-std::abs(end_y-y),sx=x<end_x?1:-1,sy=y<end_y?1:-1;
    int err=dx+dy;
    for(;;){c.set(x,y,color);if(x==end_x&&y==end_y)break;const int twice=2*err;if(twice>=dy){err+=dy;x+=sx;}if(twice<=dx){err+=dx;y+=sy;}}
}
void present(Handle id) {
    auto& e=engine(); std::lock_guard lock(e.mutex); auto& c=e.get(id);
    if(!c.window)return;
    if(e.sdl.update_texture(c.texture,nullptr,c.pixels.data(),c.width*4)!=0||
       e.sdl.render_clear(c.renderer)!=0||e.sdl.render_copy(c.renderer,c.texture,nullptr,nullptr)!=0)
        throw e.sdl.failure("SDL2 frame presentation failed");
    e.sdl.render_present(c.renderer);
}
Input poll(Handle id) {
    auto& e=engine(); std::lock_guard lock(e.mutex); auto& c=e.get(id); Input result;
    if(!c.window)return result;
    e.sdl.pump_events();
    c.quit=c.quit||e.sdl.has_event(SDL_QUIT_EVENT)!=0;
    e.sdl.flush_events(0,0xffff);
    result.quit=c.quit; result.mouse_buttons=e.sdl.mouse(&result.mouse_x,&result.mouse_y);
    return result;
}
bool key_down(Handle id,const std::string& name) {
    auto& e=engine(); std::lock_guard lock(e.mutex); auto& c=e.get(id);
    if(!c.window)return false;
    int count=0; const auto* keys=e.sdl.keyboard(&count); const int code=e.sdl.scancode_from_name(name.c_str());
    return keys && code>0&&code<count&&keys[code]!=0;
}
bool save_ppm(Handle id,const std::string& path) {
    auto& e=engine(); std::lock_guard lock(e.mutex); auto& c=e.get(id);
    std::ofstream out(path,std::ios::binary);if(!out)return false;
    out<<"P6\n"<<c.width<<" "<<c.height<<"\n255\n";
    std::vector<char> row(static_cast<std::size_t>(c.width)*3);
    for(int y=0;y<c.height;++y){
        for(int x=0;x<c.width;++x){const auto& p=c.pixels[static_cast<std::size_t>(y)*c.width+x];const auto n=static_cast<std::size_t>(x)*3;row[n]=static_cast<char>(p.r);row[n+1]=static_cast<char>(p.g);row[n+2]=static_cast<char>(p.b);}
        out.write(row.data(),static_cast<std::streamsize>(row.size()));
    }
    out.close();return !out.fail();
}

} // namespace raven::graphics
