#include "raven/graphics/engine.hpp"
#include "raven/graphics/damage_regions.hpp"
#include "raven/graphics/utf8.hpp"
#include "raven/graphics/paragraph_wrap.hpp"
#include "raven/graphics/grapheme.hpp"
#include "raven/graphics/input_state.hpp"
#include "raven/graphics/primitive_meshes.hpp"
#include "raven/graphics/sdl2_events.hpp"
#include "font5x7.hpp"

#include <algorithm>
#include <bit>
#include <new>
#include <cstring>
#include <array>
#include <charconv>
#include <numbers>
#include <cmath>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <mutex>
#include <memory>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <vector>
#include <variant>
#include <type_traits>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace raven::graphics {
namespace {
// SDL2 public ABI subset. Window/renderer/texture are opaque. Only scalar
// keyboard/button events are inspected, with the documented event stride.
struct SDL_Window;
struct SDL_Renderer;
struct SDL_Texture;
struct SDL_GameController;
struct SDL_Joystick;
using Uint32 = std::uint32_t;
using Uint8 = std::uint8_t;
constexpr Uint32 SDL_INIT_VIDEO = 0x20;
constexpr Uint32 SDL_INIT_GAMECONTROLLER=0x2000;
constexpr Uint32 SDL_WINDOW_SHOWN = 0x4, SDL_WINDOW_RESIZABLE=0x20;
constexpr int SDL_WINDOWPOS_CENTERED = 0x2fff0000;
constexpr Uint32 SDL_RENDERER_SOFTWARE = 0x1;
constexpr Uint32 SDL_RENDERER_ACCELERATED = 0x2;
constexpr Uint32 SDL_RENDERER_PRESENTVSYNC = 0x4;
constexpr Uint32 SDL_RENDERER_TARGETTEXTURE = 0x8;
constexpr int SDL_TEXTUREACCESS_STREAMING = 1;
constexpr Uint32 SDL_QUIT_EVENT = 0x100;
constexpr Uint32 SDL_RENDER_TARGETS_RESET_EVENT=0x2000, SDL_RENDER_DEVICE_RESET_EVENT=0x2001;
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
    Uint32 (*window_id)(SDL_Window*) = nullptr;
    SDL_Window* (*keyboard_focus)() = nullptr;
    SDL_Window* (*mouse_focus)() = nullptr;
    void (*get_window_size)(SDL_Window*,int*,int*) = nullptr;
    void (*set_window_size)(SDL_Window*,int,int) = nullptr;
    void (*set_window_maximum_size)(SDL_Window*,int,int) = nullptr;
    SDL_Renderer* (*create_renderer)(SDL_Window*, int, Uint32) = nullptr;
    void (*destroy_renderer)(SDL_Renderer*) = nullptr;
    int (*get_renderer_info)(SDL_Renderer*,detail::Sdl2RendererInfo*)=nullptr;
    SDL_Texture* (*create_texture)(SDL_Renderer*, Uint32, int, int, int) = nullptr;
    void (*destroy_texture)(SDL_Texture*) = nullptr;
    int (*update_texture)(SDL_Texture*, const void*, const void*, int) = nullptr;
    int (*render_clear)(SDL_Renderer*) = nullptr;
    int (*render_copy)(SDL_Renderer*, SDL_Texture*, const void*, const void*) = nullptr;
    void (*render_present)(SDL_Renderer*) = nullptr;
    void (*pump_events)() = nullptr;
    int (*wait_event_timeout)(detail::Sdl2Event*,int) = nullptr;
    void (*start_text_input)() = nullptr;
    void (*stop_text_input)() = nullptr;
    void (*free_memory)(void*) = nullptr;
    char* (*get_clipboard_text)() = nullptr;
    int (*set_clipboard_text)(const char*) = nullptr;
    int (*has_event)(Uint32) = nullptr;
    int (*peep_events)(detail::Sdl2Event*,int,int,Uint32,Uint32) = nullptr;
    void (*flush_events)(Uint32, Uint32) = nullptr;
    const Uint8* (*keyboard)(int*) = nullptr;
    int (*scancode_from_name)(const char*) = nullptr;
    Uint32 (*mouse)(int*, int*) = nullptr;
    void (*get_version)(detail::Sdl2Version*) = nullptr;
    detail::Sdl2Version version{};
    int (*num_joysticks)()=nullptr;
    int (*is_controller)(int)=nullptr;
    std::int32_t (*device_instance)(int)=nullptr;
    SDL_GameController* (*open_controller)(int)=nullptr;
    void (*close_controller)(SDL_GameController*)=nullptr;
    int (*controller_attached)(SDL_GameController*)=nullptr;
    SDL_Joystick* (*controller_joystick)(SDL_GameController*)=nullptr;
    std::int32_t (*joystick_instance)(SDL_Joystick*)=nullptr;
    std::int16_t (*controller_axis)(SDL_GameController*,int)=nullptr;
    Uint8 (*controller_button)(SDL_GameController*,int)=nullptr;
    void (*controller_update)()=nullptr;
    bool controllers_available()const{
        return num_joysticks&&is_controller&&device_instance&&open_controller&&close_controller&&
            controller_attached&&controller_joystick&&joystick_instance&&controller_axis&&controller_button&&controller_update;
    }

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
            bind(destroy_window, "SDL_DestroyWindow") && bind(window_id, "SDL_GetWindowID") &&
            bind(create_renderer, "SDL_CreateRenderer") &&
            bind(destroy_renderer, "SDL_DestroyRenderer") && bind(create_texture, "SDL_CreateTexture") &&
            bind(destroy_texture, "SDL_DestroyTexture") && bind(update_texture, "SDL_UpdateTexture") &&
            bind(render_clear, "SDL_RenderClear") && bind(render_copy, "SDL_RenderCopy") &&
            bind(render_present, "SDL_RenderPresent") && bind(pump_events, "SDL_PumpEvents") &&
            bind(start_text_input, "SDL_StartTextInput") && bind(stop_text_input, "SDL_StopTextInput") &&
            bind(free_memory, "SDL_free") &&
            bind(has_event, "SDL_HasEvent") && bind(peep_events, "SDL_PeepEvents") &&
            bind(flush_events, "SDL_FlushEvents") &&
            bind(keyboard, "SDL_GetKeyboardState") && bind(scancode_from_name, "SDL_GetScancodeFromName") &&
            bind(mouse, "SDL_GetMouseState");
        if (!ok) unload();
        else {
            // Optional symbols: old/headless SDL deployments keep working.
            bind(get_renderer_info,"SDL_GetRendererInfo");
            bind(wait_event_timeout,"SDL_WaitEventTimeout");
            bind(keyboard_focus,"SDL_GetKeyboardFocus");
            bind(mouse_focus,"SDL_GetMouseFocus");
            bind(get_window_size,"SDL_GetWindowSize");
            bind(set_window_size,"SDL_SetWindowSize");
            bind(set_window_maximum_size,"SDL_SetWindowMaximumSize");
            bind(get_clipboard_text,"SDL_GetClipboardText");
            bind(set_clipboard_text,"SDL_SetClipboardText");
            if(bind(get_version,"SDL_GetVersion"))get_version(&version);
            bind(num_joysticks,"SDL_NumJoysticks");
            bind(is_controller,"SDL_IsGameController");
            bind(device_instance,"SDL_JoystickGetDeviceInstanceID");
            bind(open_controller,"SDL_GameControllerOpen");
            bind(close_controller,"SDL_GameControllerClose");
            bind(controller_attached,"SDL_GameControllerGetAttached");
            bind(controller_joystick,"SDL_GameControllerGetJoystick");
            bind(joystick_instance,"SDL_JoystickInstanceID");
            bind(controller_axis,"SDL_GameControllerGetAxis");
            bind(controller_button,"SDL_GameControllerGetButton");
            bind(controller_update,"SDL_GameControllerUpdate");
        }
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

// Camera-space geometry: +z is forward, +x right, +y up.
Vec3 plus(Vec3 a, Vec3 b) { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
Vec3 minus(Vec3 a, Vec3 b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
Vec3 scale(Vec3 a, double s) { return {a.x*s,a.y*s,a.z*s}; }
double dot(Vec3 a,Vec3 b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
Vec3 cross(Vec3 a,Vec3 b) { return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }
bool valid_component(double n) { return std::isfinite(n) && std::abs(n)<=1e9; }
void validate(Vec3 p) {
    if (!valid_component(p.x)||!valid_component(p.y)||!valid_component(p.z))
        throw std::runtime_error("3D coordinates must be finite and within +/-1e9.");
}
void validate(Vec4 p) {
    if (!valid_component(p.x)||!valid_component(p.y)||!valid_component(p.z)||!valid_component(p.w))
        throw std::runtime_error("4D coordinates must be finite and within +/-1e9.");
}
Vec3 unit(Vec3 p) {
    const double n=std::hypot(p.x,p.y,p.z);
    if (!(n>1e-9)) throw std::runtime_error("Camera direction/up must not be degenerate.");
    return scale(p,1/n);
}
struct View {
    Vec3 eye{0,0,-5},right{1,0,0},up{0,1,0},forward{0,0,1};
    double tan_y=std::tan(std::numbers::pi/6),near_plane=0.05,far_plane=1000,ortho_half_height=0;
};
View make_view(const Camera& camera) {
    validate(camera.eye); validate(camera.target); validate(camera.up);
    if (!std::isfinite(camera.fov_y)||camera.fov_y<1||camera.fov_y>170 ||
        !std::isfinite(camera.near_plane)||camera.near_plane<1e-6 ||
        !std::isfinite(camera.far_plane)||camera.far_plane<=camera.near_plane||camera.far_plane>1e12)
        throw std::runtime_error("Camera requires FOV 1..170 and 1e-6 <= near < far <= 1e12.");
    if(!std::isfinite(camera.orthographic_height)||
       (camera.orthographic_height!=0&&(camera.orthographic_height<1e-6||camera.orthographic_height>1e12)))
        throw std::runtime_error("Orthographic height requires 1e-6..1e12 (or zero for perspective).");
    const Vec3 forward=unit(minus(camera.target,camera.eye));
    const Vec3 right=unit(cross(unit(camera.up),forward));
    return {camera.eye,right,cross(forward,right),forward,
            std::tan(camera.fov_y*std::numbers::pi/360),camera.near_plane,camera.far_plane,camera.orthographic_height*.5};
}
Vec3 view_space(const View& v,Vec3 p) {
    p=minus(p,v.eye);
    return {dot(p,v.right),dot(p,v.up),dot(p,v.forward)};
}
double plane_distance(const View& v,double aspect,Vec3 p,int plane) {
    if(plane==0)return p.z-v.near_plane;
    if(plane==1)return v.far_plane-p.z;
    const double half_y=v.ortho_half_height>0?v.ortho_half_height:p.z*v.tan_y;
    switch (plane) {
        case 2: return half_y*aspect+p.x;
        case 3: return half_y*aspect-p.x;
        case 4: return half_y+p.y;
        default:return half_y-p.y;
    }
}
Vec3 intersect(Vec3 a,Vec3 b,double da,double db) {
    return plus(a,scale(minus(b,a),da/(da-db)));
}
bool clip3(const View& v,double aspect,Vec3& a,Vec3& b) {
    for(int p=0;p<6;++p){
        const double da=plane_distance(v,aspect,a,p),db=plane_distance(v,aspect,b,p);
        if(da<0&&db<0)return false;
        if(da<0)a=intersect(a,b,da,db);
        else if(db<0)b=intersect(a,b,da,db);
    }
    return true;
}
struct Vertex { Vec3 p; Vec2 uv{}; };
// Clipping a convex triangle by six half-spaces needs at most nine
// vertices in exact arithmetic. Keep both working polygons on the stack,
// with a vector spill only if floating-point degeneracy exceeds that bound.
// Preserve previous order, duplicates, interpolation and inclusive planes.
class ClipPolygon {
    std::array<Vertex,12> inline_vertices{};
    std::vector<Vertex> overflow;
    std::size_t count=0;
public:
    std::size_t size()const noexcept{return count;}
    bool empty()const noexcept{return !count;}
    const Vertex& operator[](std::size_t i)const noexcept{
        return count<=inline_vertices.size()?inline_vertices[i]:overflow[i];
    }
    void clear()noexcept{count=0;overflow.clear();}
    void push_back(Vertex v){
        if(count<inline_vertices.size())inline_vertices[count]=v;
        else{
            if(count==inline_vertices.size())
                overflow.assign(inline_vertices.begin(),inline_vertices.end());
            overflow.push_back(v);
        }
        ++count;
    }
};
template<class Emit>
std::size_t clip_triangle(const View& v,double aspect,Vertex a,Vertex b,Vertex c,Emit&& emit) {
    ClipPolygon first,next;
    first.push_back(a);first.push_back(b);first.push_back(c);
    auto* polygon=&first;auto* dest=&next;
    for(int p=0;p<6&&!polygon->empty();++p){
        dest->clear();
        Vertex prev=(*polygon)[polygon->size()-1];
        double dp=plane_distance(v,aspect,prev.p,p);
        for(std::size_t i=0;i<polygon->size();++i){
            const auto cur=(*polygon)[i];
            const double dc=plane_distance(v,aspect,cur.p,p);
            if((dp<0)!=(dc<0)){
                const double t=dp/(dp-dc);
                dest->push_back({intersect(prev.p,cur.p,dp,dc),
                    {prev.uv.x+(cur.uv.x-prev.uv.x)*t,prev.uv.y+(cur.uv.y-prev.uv.y)*t}});
            }
            if(dc>=0)dest->push_back(cur);
            prev=cur;dp=dc;
        }
        std::swap(polygon,dest);
    }
    for(std::size_t i=2;i<polygon->size();++i)
        emit((*polygon)[0],(*polygon)[i-1],(*polygon)[i]);
    return polygon->size();
}

struct Canvas {
    int width, height;
    std::vector<Color> pixels;
    std::vector<float> depth; // reciprocal view-space z: larger is closer
    View view;
    Camera2 camera2;
    double camera2_cos=1.0,camera2_sin=0.0;
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    SDL_Texture* texture = nullptr;
    bool quit = false, text_enabled=false, ordered_ui=false,resizable=false;
    bool drag_events=false,drag_pressed=false,drag_cancel_pending=false;
    bool clipboard_events=false,wheel_events=false,cull_backfaces=false,smooth_textures=false;
    bool full_upload=true,recreate_texture=false;
    detail::DamageRegions upload_damage;
    std::uint64_t revision=0;
    PresentStats upload_stats{};
    // No counter allocation or writes for ordinary canvases.
    std::unique_ptr<TriangleProfileStats> triangle_stats;
    detail::InputTracker input;
    Uint32 native_id=0;
    std::vector<detail::Sdl2Event> pending_events;
    bool pending_overflow=false,pending_exposed=false;
    int last_mouse_x=0,last_mouse_y=0;
    void mark_external(){
        ++revision;full_upload=true;upload_damage.reset();
    }
    void mark_ui(std::optional<UiDamage> region){
        ++revision;
        if(!region){full_upload=true;upload_damage.reset();return;}
        if(full_upload)return;
        if(!upload_damage.add(*region,width,height))full_upload=true;
    }
    Canvas(int w, int h) : width(w), height(h),
        pixels(static_cast<std::size_t>(w) * h, Color{0,0,0,255}) {}
    void require_owner() const {
        if (window && std::this_thread::get_id() != main_thread)
            throw std::runtime_error("Window operations must run on Raven's main thread.");
    }
    void ensure_depth() {
        if(depth.empty())depth.resize(pixels.size(),0);
    }
    void reset_depth() { std::fill(depth.begin(),depth.end(),0); }
    void depth_pixel(int x,int y,double inverse_z,Color color) {
        if(x<0||x>=width||y<0||y>=height||!std::isfinite(inverse_z)||inverse_z<=0)return;
        const auto i=static_cast<std::size_t>(y)*width+x;
        const float z=static_cast<float>(inverse_z);
        if(z>depth[i]){depth[i]=z;pixels[i]=color;}
    }
    void set(int x, int y, Color c) {
        if (x >= 0 && y >= 0 && x < width && y < height)
            pixels[static_cast<std::size_t>(y) * width + x] = c;
    }
};
static_assert(sizeof(Color) == 4, "RGBA pixels must occupy four bytes");

// Imported meshes have at most 65,536 vertices, so retained face
// indices need only 16 bits, rather than size_t for every face.
struct CompactMeshFace {std::array<std::uint16_t,3> indices;Color color;};
struct CompactTexturedMeshFace {
    std::array<std::uint16_t,3> indices,uv_indices;
    Color tint;
};
struct RetainedTextureGeometry {
    std::vector<Vec2> uvs;
    std::vector<CompactTexturedMeshFace> faces;
};
static_assert(max_mesh_vertices<=std::size_t(std::numeric_limits<std::uint16_t>::max())+1);
struct MeshBounds3 {Vec3 lo,hi;};
struct RetainedMesh3 {
    std::vector<Vec3> vertices;
    std::optional<MeshBounds3> bounds;
    void prepare_bounds(std::size_t face_count){
        // Small/common meshes never pay per-draw bound transformations.
        if(vertices.size()<64||face_count<64)return;
        MeshBounds3 b{vertices.front(),vertices.front()};
        for(const auto p:vertices){
            b.lo={std::min(b.lo.x,p.x),std::min(b.lo.y,p.y),std::min(b.lo.z,p.z)};
            b.hi={std::max(b.hi.x,p.x),std::max(b.hi.y,p.y),std::max(b.hi.z,p.z)};
        }
        bounds=b;
    }

    std::variant<std::vector<CompactMeshFace>,RetainedTextureGeometry> geometry;
    std::size_t bytes() const {
        const auto positions=vertices.capacity()*sizeof(Vec3)+(bounds?sizeof(MeshBounds3):0);
        if(const auto* solid=std::get_if<std::vector<CompactMeshFace>>(&geometry))
            return positions+solid->capacity()*sizeof(CompactMeshFace);
        const auto& textured=std::get<RetainedTextureGeometry>(geometry);
        return positions+textured.uvs.capacity()*sizeof(Vec2)
                        +textured.faces.capacity()*sizeof(CompactTexturedMeshFace);
    }
};

struct MeshBounds4 {Vec4 lo,hi;};
struct RetainedMesh4 {
    std::vector<Vec4> vertices;
    std::vector<CompactMeshFace> faces;
    std::optional<MeshBounds4> bounds;
    void prepare_bounds(std::size_t face_count){
        // Dense geometry amortizes sixteen transformed corner checks.
        if(vertices.size()<64||face_count<64)return;
        MeshBounds4 b{vertices.front(),vertices.front()};
        for(const auto p:vertices){
            b.lo={std::min(b.lo.x,p.x),std::min(b.lo.y,p.y),std::min(b.lo.z,p.z),std::min(b.lo.w,p.w)};
            b.hi={std::max(b.hi.x,p.x),std::max(b.hi.y,p.y),std::max(b.hi.z,p.z),std::max(b.hi.w,p.w)};
        }
        bounds=b;
    }
    std::size_t bytes() const {
        return vertices.capacity()*sizeof(Vec4)+faces.capacity()*sizeof(CompactMeshFace)+(bounds?sizeof(MeshBounds4):0);
    }
};

struct RetainedTileMap {
    Handle atlas;
    int atlas_width,atlas_height,tile_width,tile_height,atlas_cols,atlas_rows,columns,rows;
    std::vector<std::uint32_t> tiles;
};
struct CompactAnimationFrame {int x,y,width,height;std::uint32_t end_ms;};
static_assert(sizeof(CompactAnimationFrame)==20);
struct RetainedAnimation {Handle atlas;int atlas_width,atlas_height;std::vector<CompactAnimationFrame> frames;};
struct MeshPick4Homogeneous {long double u,v,z,denominator;};
class Engine {
public:
    std::mutex mutex;
    Sdl sdl;
    std::unordered_map<Handle, Canvas> canvases;
    std::unordered_map<Handle, RetainedMesh3> meshes;
    std::unordered_map<Handle, RetainedMesh4> meshes4;
    std::unordered_map<Handle, RetainedTileMap> tilemaps;
    std::size_t tilemap_bytes=0;
    std::unordered_map<Handle,RetainedAnimation> animations;
    std::size_t animation_bytes=0;
    std::vector<Vec4> mesh4_scratch;
    std::vector<MeshPick4Homogeneous> mesh4_pick_scratch; // dense ray queries, engine lock
    std::vector<Vec3> mesh_view_scratch; // shared under the engine mutex
    std::vector<Vec3> mesh_smooth_scratch; // opt-in transformed vertex normals
    std::size_t mesh_bytes=0;
    Handle next = 1; // shared ID space prevents canvas/mesh handle aliasing
    std::size_t total_pixels = 0;
    bool video = false;
    std::size_t window_count=0;
    // Once a second window is opened, retain routing until SDL video shuts
    // down so events already queued for the surviving window are not lost.
    bool multiwindow=false,text_active=false;
    struct PadSlot{SDL_GameController* controller=nullptr;std::int32_t id=-1;std::uint32_t previous=0;};
    std::array<PadSlot,max_gamepads> pads{};
    bool gamepads_active=false;

    ~Engine() {
        close_gamepads();
        for (auto& [_, c] : canvases) destroy(c);
    }
    void close_gamepads(){
        if(!gamepads_active)return;
        for(auto& pad:pads)if(pad.controller){sdl.close_controller(pad.controller);pad={};}
        sdl.quit(SDL_INIT_GAMECONTROLLER);gamepads_active=false;
    }
    static void require_gamepad_owner(){
        if(std::this_thread::get_id()!=main_thread)throw std::runtime_error("Gamepad operations must run on Raven's main thread.");
    }
    GamepadSnapshot poll_gamepads(){
        GamepadSnapshot result;
        sdl.controller_update();
        for(auto& pad:pads)if(pad.controller&&!sdl.controller_attached(pad.controller)){
            sdl.close_controller(pad.controller);pad={};
        }
        const int devices=sdl.num_joysticks();
        if(devices<0)throw sdl.failure("SDL2 controller enumeration failed");
        constexpr int max_devices=128;
        result.overflow=devices>max_devices;
        for(int i=0;i<std::min(devices,max_devices);++i){
            if(!sdl.is_controller(i))continue;
            const auto id=sdl.device_instance(i);
            if(id<0)continue;
            if(std::any_of(pads.begin(),pads.end(),[&](const auto& pad){return pad.controller&&pad.id==id;}))continue;
            auto free=std::find_if(pads.begin(),pads.end(),[](const auto& pad){return !pad.controller;});
            if(free==pads.end()){result.overflow=true;continue;}
            auto* controller=sdl.open_controller(i);if(!controller)continue;
            auto* joystick=sdl.controller_joystick(controller);
            if(!joystick||sdl.joystick_instance(joystick)!=id||!sdl.controller_attached(controller)){
                sdl.close_controller(controller);continue;
            }
            *free={controller,id,0};
        }
        for(auto& pad:pads)if(pad.controller){
            auto& out=result.pads[result.count++];out.id=pad.id;
            for(std::size_t i=0;i<gamepad_axes;++i)out.axes[i]=sdl.controller_axis(pad.controller,static_cast<int>(i));
            for(std::size_t i=0;i<gamepad_buttons;++i)if(sdl.controller_button(pad.controller,static_cast<int>(i)))
                out.buttons|=std::uint32_t{1}<<i;
            out.pressed=out.buttons&~pad.previous;out.released=pad.previous&~out.buttons;pad.previous=out.buttons;
        }
        for(std::size_t i=1;i<result.count;++i)
            for(std::size_t j=i;j>0&&result.pads[j-1].id>result.pads[j].id;--j)
                std::swap(result.pads[j-1],result.pads[j]);
        // Snapshot polling does not consume window or text input. Discard
        // only the joystick/controller event range, without changing SDL's
        // process-wide event-state options (which may flush unrelated events).
        std::array<detail::Sdl2Event,64> events{};
        constexpr Uint32 first=0x600,last=0x6ff;
        for(int batch=0;batch<16;++batch){
            const auto n=sdl.peep_events(events.data(),static_cast<int>(events.size()),detail::sdl_getevent,first,last);
            if(n<0)throw sdl.failure("SDL2 controller event retrieval failed");
            if(n<static_cast<int>(events.size()))break;
            // The final full batch may have an unconsumed suffix.
            if(batch==15)result.overflow=true;
        }
        return result;
    }

    static std::size_t pixel_count(int w,int h){
        if(w<=0||h<=0||w>4096||h>4096)
            throw std::runtime_error("Graphics dimensions must be between 1 and 4096.");
        return static_cast<std::size_t>(w)*h;
    }

    Handle create(int w, int h) {
        const auto count=pixel_count(w,h);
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
    const RetainedAnimation& get_animation(Handle id)const{
        const auto it=animations.find(id);
        if(it==animations.end())throw std::runtime_error("Invalid or closed animation handle.");
        return it->second;
    }
    RetainedTileMap& get_tilemap(Handle handle){
        auto it=tilemaps.find(handle);
        if(it==tilemaps.end())throw std::runtime_error("Invalid or closed tile map handle.");
        return it->second;
    }
    const RetainedMesh3& get_mesh(Handle handle) const {
        const auto it=meshes.find(handle);
        if(it==meshes.end())throw std::runtime_error("Invalid or closed retained mesh handle.");
        return it->second;
    }
    const RetainedMesh4& get_mesh4(Handle handle) const {
        const auto it=meshes4.find(handle);
        if(it==meshes4.end())throw std::runtime_error("Invalid or closed retained 4D mesh handle.");
        return it->second;
    }
    Canvas& get_write(Handle handle) {
        auto& c=get(handle);c.mark_external();return c;
    }
    std::size_t checked_resize(const Canvas& c,int w,int h) const {
        const auto count=pixel_count(w,h);
        if(total_pixels-c.pixels.size()+count>32u*1024u*1024u)
            throw std::runtime_error("Graphics canvas capacity exceeded.");
        return count;
    }
    bool resize_surface(Canvas& c,int w,int h,bool preserve){
        const auto count=checked_resize(c,w,h);
        if(w==c.width&&h==c.height)return false;
        const auto total=total_pixels-c.pixels.size()+count;
        // Allocate and copy before publishing the new dimensions. The
        // replacement owns exactly the new allocation, releasing the
        // old storage even on a shrink.
        std::vector<Color> replacement(count,{0,0,0,255});
        if(preserve){
            const int copied_width=std::min(w,c.width),copied_height=std::min(h,c.height);
            for(int y=0;y<copied_height;++y){
                const auto from=c.pixels.begin()+static_cast<std::size_t>(y)*c.width;
                auto to=replacement.begin()+static_cast<std::size_t>(y)*w;
                std::copy_n(from,copied_width,to);
            }
        }
        c.pixels.swap(replacement);
        // Projection/depth correspond to the old viewport. Retain the
        // camera parameters, but release the obsolete depth allocation.
        std::vector<float>().swap(c.depth);
        c.width=w;c.height=h;total_pixels=total;
        c.mark_external();if(c.window)c.recreate_texture=true;return true;
    }
    void sync_text_input(){
        if(!multiwindow||!video)return;
        const auto focus=sdl.keyboard_focus();
        bool enabled=false;
        for(const auto& [_,c]:canvases)if(c.window&&c.window==focus){enabled=c.text_enabled;break;}
        if(enabled==text_active)return;
        if(enabled)sdl.start_text_input();else sdl.stop_text_input();
        text_active=enabled;
    }
    void reset_for(Canvas& c,bool replace_texture){
        if(replace_texture)c.recreate_texture=true;
        c.full_upload=true;c.upload_damage.reset();c.pending_exposed=true;
    }
    static bool window_event_type(Uint32 type){
        return type==detail::sdl_windowevent||type==detail::sdl_keydown||type==detail::sdl_keyup||
            type==detail::sdl_textinput||type==detail::sdl_motion||type==detail::sdl_buttondown||
            type==detail::sdl_buttonup||type==detail::sdl_wheel;
    }
    // SDL video/queue is process-global. Drain once in physical order and
    // keep only pointer-free supported events. A poll for one window must
    // never destroy another window's input or presentation state.
    void collect_multi(Canvas& requested){
        sdl.pump_events();
        std::array<detail::Sdl2Event,64> batch{};
        for(int n=0;n<1024;++n){
            const int received=sdl.peep_events(batch.data(),static_cast<int>(batch.size()),
                detail::sdl_getevent,0,0xffff);
            if(received<0)throw sdl.failure("SDL2 event retrieval failed");
            if(received>static_cast<int>(batch.size()))throw std::runtime_error("Invalid SDL2 event count.");
            for(int i=0;i<received;++i){
                const auto& event=batch[static_cast<std::size_t>(i)];
                const auto type=event.type();
                if(type==detail::sdl_textediting_ext){sdl.free_memory(event.extended_text());continue;}
                if(type==detail::sdl_dropfile||type==detail::sdl_droptext){sdl.free_memory(event.drop_text());continue;}
                if(type==SDL_QUIT_EVENT){
                    for(auto& [_,c]:canvases)if(c.window)c.quit=true;
                    continue;
                }
                if(type==SDL_RENDER_DEVICE_RESET_EVENT||type==SDL_RENDER_TARGETS_RESET_EVENT){
                    for(auto& [_,c]:canvases)if(c.window)reset_for(c,type==SDL_RENDER_DEVICE_RESET_EVENT);
                    continue;
                }
                if(!window_event_type(type))continue;
                Canvas* target=nullptr;
                const auto id=event.window_id();
                if(!id)target=&requested; // synthetic SDL events without a window ID
                else for(auto& [_,c]:canvases)if(c.window&&c.native_id==id){target=&c;break;}
                if(!target)continue; // destroyed/unowned native window
                if(type==detail::sdl_windowevent){
                    const auto kind=event.window_event();
                    if(kind==detail::sdl_close)target->quit=true;
                    if(kind==detail::sdl_shown||kind==detail::sdl_exposed||kind==detail::sdl_maximized||kind==detail::sdl_restored)
                        target->pending_exposed=true;
                }
                if(target->pending_overflow)continue;
                if(target->pending_events.size()>=max_pending_window_events){
                    target->pending_events.clear();target->pending_overflow=true;continue;
                }
                target->pending_events.push_back(event);
            }
            if(received<static_cast<int>(batch.size())){sync_text_input();return;}
        }
        // A perpetually flooded global queue cannot yield a trustworthy
        // ordered prefix. Cancel gestures and let callers resync snapshots.
        for(auto& [_,c]:canvases)if(c.window){c.pending_events.clear();c.pending_overflow=true;}
        sync_text_input();
    }
    void destroy(Canvas& c) {
        if (c.texture) sdl.destroy_texture(c.texture);
        if (c.renderer) sdl.destroy_renderer(c.renderer);
        if (c.window) {
            if(!multiwindow&&c.text_enabled){sdl.stop_text_input();text_active=false;}
            sdl.destroy_window(c.window);
            --window_count;
        }
        c.texture = nullptr; c.renderer = nullptr; c.window = nullptr;c.native_id=0;
        if (video && window_count==0) {
            if(text_active)sdl.stop_text_input();
            sdl.quit(SDL_INIT_VIDEO);video=false;multiwindow=false;text_active=false;
        }else if(multiwindow)sync_text_input();
    }
};
Engine& engine() { static Engine e; return e; }

double aspect(const Canvas& c) { return static_cast<double>(c.width)/c.height; }
Vec3 screen_space(const View& view,int width,int height,Vec3 p) {
    if(view.ortho_half_height>0){
        const double pixels_per_unit=0.5*height/view.ortho_half_height;
        return {0.5*width+pixels_per_unit*p.x,0.5*height-pixels_per_unit*p.y,p.z};
    }
    const double focal=0.5*height/view.tan_y;
    return {0.5*width+focal*p.x/p.z,0.5*height-focal*p.y/p.z,p.z};
}
Vec3 screen_space(const Canvas& c,Vec3 p) {return screen_space(c.view,c.width,c.height,p);}
// Clipping should bound projection, but cancellation at extreme coordinates
// must never feed a non-finite or unbounded value to an integer raster index.
bool bounded_screen(const Canvas& c,Vec3& p) {
    if(!std::isfinite(p.z)||p.z<=0)return false;
    p=screen_space(c,p);
    if(!std::isfinite(p.x)||!std::isfinite(p.y))return false;
    p.x=std::clamp(p.x,0.0,static_cast<double>(c.width));
    p.y=std::clamp(p.y,0.0,static_cast<double>(c.height));
    return true;
}
void draw_line_view(Canvas& c,Vec3 a,Vec3 b,Color color) {
    if(!clip3(c.view,aspect(c),a,b))return;
    if(!bounded_screen(c,a)||!bounded_screen(c,b))return;
    c.ensure_depth();
    const double dx=b.x-a.x,dy=b.y-a.y;
    const int steps=std::max(1,static_cast<int>(std::ceil(std::max(std::abs(dx),std::abs(dy)))));
    const auto raster=[&]<bool Orthographic>(){
        for(int i=0;i<=steps;++i){
            const double t=static_cast<double>(i)/steps;
            const int x=std::clamp(static_cast<int>(std::floor(a.x+t*dx)),0,c.width-1);
            const int y=std::clamp(static_cast<int>(std::floor(a.y+t*dy)),0,c.height-1);
            if constexpr(Orthographic)c.depth_pixel(x,y,1/std::lerp(a.z,b.z,t),color);
            else c.depth_pixel(x,y,(1-t)/a.z+t/b.z,color);
        }
    };
    if(c.view.ortho_half_height>0)raster.template operator()<true>();
    else raster.template operator()<false>();
}
void draw_line3(Canvas& c,Vec3 a,Vec3 b,Color color) {
    draw_line_view(c,view_space(c.view,a),view_space(c.view,b),color);
}
double edge(Vec3 a,Vec3 b,double x,double y) {
    return (b.x-a.x)*(y-a.y)-(b.y-a.y)*(x-a.x);
}
Color multiply(Color a,Color b) {
    return {static_cast<uint8_t>((a.r*b.r+127)/255),static_cast<uint8_t>((a.g*b.g+127)/255),
            static_cast<uint8_t>((a.b*b.b+127)/255),255};
}
// Saturate at Raven's maximum exactly representable integer. Profiling
// counts triangles, never pixels, and is disabled unless explicitly enabled.
void triangle_increment(std::uint64_t& value){
    if(value<9007199254740991ULL)++value;
}
// UVs are normalized edge coordinates. Bilinear sampling treats the
// source as opaque RGB, exactly like the existing nearest sampler.
Color sample_texture_bilinear(const Canvas& texture,double u,double v){
    constexpr std::uint64_t one=65536,den=one*one;
    struct Axis{int a,b;std::uint64_t f;};
    const auto axis=[&](double p,int n)->Axis{
        const auto x=std::clamp(std::clamp(p,0.,1.)*n-.5,0.,static_cast<double>(n-1));
        const int a=static_cast<int>(x);
        return {a,std::min(a+1,n-1),static_cast<std::uint64_t>(std::lround((x-a)*one))};
    };
    const auto x=axis(u,texture.width),y=axis(v,texture.height);
    const auto* a=texture.pixels.data()+static_cast<std::size_t>(y.a)*texture.width;
    const auto* b=texture.pixels.data()+static_cast<std::size_t>(y.b)*texture.width;
    const std::array<Color,4> samples{a[x.a],a[x.b],b[x.a],b[x.b]};
    const std::array<std::uint64_t,4> weights{(one-x.f)*(one-y.f),x.f*(one-y.f),(one-x.f)*y.f,x.f*y.f};
    const auto channel=[&](std::uint8_t Color::* field){
        std::uint64_t sum=0;for(std::size_t i=0;i<4;++i)sum+=weights[i]*(samples[i].*field);
        return static_cast<std::uint8_t>((sum+den/2)/den);
    };
    return {channel(&Color::r),channel(&Color::g),channel(&Color::b),255};
}
template<bool Orthographic,bool Smooth=false,bool Bilinear=false>
void raster_triangle_impl(Canvas& c,Vertex va,Vertex vb,Vertex vd,Color color,const Canvas* tex) {
    auto* profile=c.triangle_stats.get();
    if(profile)triangle_increment(profile->projected);
    Vec3 a=va.p,b=vb.p,d=vd.p;
    if(!bounded_screen(c,a)||!bounded_screen(c,b)||!bounded_screen(c,d)){
        if(profile)triangle_increment(profile->invalid);
        return;
    }
    const double area=edge(a,b,d.x,d.y);
    if(!std::isfinite(area)||std::abs(area)<1e-10){
        if(profile)triangle_increment(profile->invalid);
        return;
    }
    // Screen Y points down, so a forward-facing (view-space -Z)
    // winding has positive signed screen area. Clipping preserves it.
    // Reject before allocating depth or entering the pixel loops.
    if(c.cull_backfaces&&area<0){
        if(profile)triangle_increment(profile->backfaces);
        return;
    }
    if(profile)triangle_increment(profile->rasterized);
    const int x0=std::max(0,static_cast<int>(std::floor(std::min({a.x,b.x,d.x}))));
    const int x1=std::min(c.width-1,static_cast<int>(std::ceil(std::max({a.x,b.x,d.x}))));
    const int y0=std::max(0,static_cast<int>(std::floor(std::min({a.y,b.y,d.y}))));
    const int y1=std::min(c.height-1,static_cast<int>(std::ceil(std::max({a.y,b.y,d.y}))));
    c.ensure_depth();
    const double ia=Orthographic?1.0:1/a.z,ib=Orthographic?1.0:1/b.z,id=Orthographic?1.0:1/d.z;
    for(int y=y0;y<=y1;++y)for(int x=x0;x<=x1;++x){
        const double wa=edge(b,d,x+0.5,y+0.5)/area;
        const double wb=edge(d,a,x+0.5,y+0.5)/area;
        const double wd=edge(a,b,x+0.5,y+0.5)/area;
        if(wa < -1e-10 || wb < -1e-10 || wd < -1e-10)continue;
        const double qa=wa*ia,qb=wb*ib,qd=wd*id;
        double z;
        if constexpr(Orthographic){
            // Parallel projection interpolates view-space depth linearly.
            // Convert to reciprocal depth for the existing comparison.
            const double linear_z=wa*a.z+wb*b.z+wd*d.z;
            if(!std::isfinite(linear_z)||linear_z<=0)continue;
            z=1/linear_z;
        }else z=qa+qb+qd;
        if(!std::isfinite(z)||z<=0)continue;
        if(static_cast<float>(z)<=c.depth[static_cast<std::size_t>(y)*c.width+x])continue;
        Color result=color;
        if constexpr(Smooth){
            // uv.x transports scalar lighting through ordinary triangle
            // clipping; untextured Gouraud has no extra vertex fields.
            const double intensity=(qa*va.uv.x+qb*vb.uv.x+qd*vd.uv.x)/(Orthographic?1.0:z);
            if(!std::isfinite(intensity))continue;
            const double value=std::clamp(intensity,0.,1.);
            const auto shade=[=](std::uint8_t channel){return static_cast<std::uint8_t>(std::lround(channel*value));};
            result={shade(color.r),shade(color.g),shade(color.b),color.a};
        }else if(tex){
            // Perspective uses u/z and v/z; orthographic coordinates are
            // affine in screen space. Both use the same clamp sampler.
            const double uv_divisor=Orthographic?1.0:z;
            const double u=(qa*va.uv.x+qb*vb.uv.x+qd*vd.uv.x)/uv_divisor;
            const double v=(qa*va.uv.y+qb*vb.uv.y+qd*vd.uv.y)/uv_divisor;
            if(!std::isfinite(u)||!std::isfinite(v))continue;
            if constexpr(Bilinear)result=multiply(sample_texture_bilinear(*tex,u,v),color);
            else{
                const int tx=std::min(tex->width-1,static_cast<int>(std::clamp(u,0.,1.)*tex->width));
                const int ty=std::min(tex->height-1,static_cast<int>(std::clamp(v,0.,1.)*tex->height));
                result=multiply(tex->pixels[static_cast<std::size_t>(ty)*tex->width+tx],color);
            }
        }
        c.depth_pixel(x,y,z,result);
    }
}
template<bool Smooth=false>
void raster_triangle(Canvas& c,Vertex a,Vertex b,Vertex d,Color color,const Canvas* tex=nullptr){
    // Select projection and sampler once per triangle, not per pixel.
    if constexpr(!Smooth){
        if(tex&&c.smooth_textures){
            if(c.view.ortho_half_height>0)raster_triangle_impl<true,false,true>(c,a,b,d,color,tex);
            else raster_triangle_impl<false,false,true>(c,a,b,d,color,tex);
            return;
        }
    }
    if(c.view.ortho_half_height>0)raster_triangle_impl<true,Smooth>(c,a,b,d,color,tex);
    else raster_triangle_impl<false,Smooth>(c,a,b,d,color,tex);
}
template<bool Smooth=false>
void draw_triangle_view(Canvas& c,Vertex a,Vertex b,Vertex d,Color color,const Canvas* tex=nullptr){
    auto* profile=c.triangle_stats.get();
    if(profile)triangle_increment(profile->submitted);
    const double ratio=aspect(c);
    // Most small mesh triangles are fully visible. Avoid constructing and
    // reallocating the clipping polygon for faces entirely inside the frustum.
    bool inside=true;
    for(int plane=0;plane<6;++plane){
        if(!(plane_distance(c.view,ratio,a.p,plane)>=0 &&
             plane_distance(c.view,ratio,b.p,plane)>=0 &&
             plane_distance(c.view,ratio,d.p,plane)>=0)){
            inside=false;
            break;
        }
    }
    if(inside){
        raster_triangle<Smooth>(c,a,b,d,color,tex);
        return;
    }
    if(profile)triangle_increment(profile->frustum_crossing);
    const auto count=clip_triangle(c.view,ratio,a,b,d,[&](Vertex first,Vertex prev,Vertex cur){
        raster_triangle<Smooth>(c,first,prev,cur,color,tex);
    });
    if(profile&&count<3)triangle_increment(profile->fully_clipped);
}

void draw_triangle(Canvas& c,Vertex a,Vertex b,Vertex d,Color color,const Canvas* tex=nullptr){
    a.p=view_space(c.view,a.p);b.p=view_space(c.view,b.p);d.p=view_space(c.view,d.p);
    draw_triangle_view(c,a,b,d,color,tex);
}

double near4(double distance) {
    if(!std::isfinite(distance)||distance<0.01||distance>1e9)
        throw std::runtime_error("4D projection distance must be 0.01..1e9.");
    return std::max(1e-6,distance*1e-6);
}
Vec3 project4_unchecked(Vec4 p,double distance) {
    const double factor=distance/(distance-p.w);
    return {p.x*factor,p.y*factor,p.z*factor};
}
Vec4 interpolate(Vec4 a,Vec4 b,double t) {
    return {std::lerp(a.x,b.x,t),std::lerp(a.y,b.y,t),std::lerp(a.z,b.z,t),std::lerp(a.w,b.w,t)};
}
Vec4 intersect4(Vec4 a,Vec4 b,double max_w) {
    auto point=interpolate(a,b,std::clamp((max_w-a.w)/(b.w-a.w),0.,1.));
    point.w=max_w; // avoid roundoff crossing the projection singularity
    return point;
}
void draw_line4(Canvas& canvas,Vec4 a,Vec4 b,double distance,double max_w,Color color){
    if(a.w>max_w&&b.w>max_w)return;
    if(a.w>max_w)a=intersect4(a,b,max_w);
    else if(b.w>max_w)b=intersect4(b,a,max_w);
    draw_line3(canvas,project4_unchecked(a,distance),project4_unchecked(b,distance),color);
}
void draw_triangle4(Canvas& canvas,Vec4 a,Vec4 b,Vec4 c,double distance,double max_w,Color color) {
    // Sutherland-Hodgman clipping against a single 4D near plane produces
    // at most four vertices. Project only after clipping; a clipped edge
    // remains straight under perspective projection.
    const std::array<Vec4,3> input{a,b,c};
    std::array<Vec4,4> polygon{};
    std::size_t count=0;
    Vec4 prev=input.back();
    bool prev_inside=prev.w<=max_w;
    for(auto cur:input){
        const bool inside=cur.w<=max_w;
        if(inside!=prev_inside)polygon[count++]=intersect4(prev,cur,max_w);
        if(inside)polygon[count++]=cur;
        prev=cur;prev_inside=inside;
    }
    if(count<3)return;
    const auto first=project4_unchecked(polygon[0],distance);
    for(std::size_t i=2;i<count;++i)
        draw_triangle(canvas,{first},{project4_unchecked(polygon[i-1],distance)},
                      {project4_unchecked(polygon[i],distance)},color);
}
template<class Point>
void validate_mesh(std::span<const Point> vertices,std::span<const MeshFace> faces) {
    if(vertices.size()>max_mesh_vertices||faces.size()>max_mesh_faces)
        throw std::runtime_error("Mesh exceeds vertex or face capacity.");
    for(const auto& point:vertices)validate(point);
    for(const auto& face:faces)for(auto index:face.indices)
        if(index>=vertices.size())throw std::runtime_error("Mesh face index is out of bounds.");
}

void validate_textured_mesh(std::span<const Vec3> points,std::span<const Vec2> uvs,
                            std::span<const TexturedMeshFace> faces){
    if(points.size()>max_mesh_vertices||uvs.size()>max_mesh_vertices||faces.size()>max_mesh_faces)
        throw std::runtime_error("Textured mesh exceeds vertex, UV or face capacity.");
    for(auto point:points)validate(point);
    for(auto uv:uvs)if(!valid_component(uv.x)||!valid_component(uv.y))
        throw std::runtime_error("Texture coordinates must be finite and within +/-1e9.");
    for(const auto& face:faces)for(std::size_t i=0;i<3;++i){
        if(face.indices[i]>=points.size())throw std::runtime_error("Mesh face index is out of bounds.");
        if(face.uv_indices[i]>=uvs.size())throw std::runtime_error("Mesh UV index is missing or out of bounds.");
    }
}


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
bool gamepads_available(){
    auto& e=engine();std::lock_guard lock(e.mutex);return e.sdl.load()&&e.sdl.controllers_available();
}
bool gamepads_open(){
    auto& e=engine();std::lock_guard lock(e.mutex);Engine::require_gamepad_owner();
    if(e.gamepads_active)return false;
    if(!e.sdl.load()||!e.sdl.controllers_available())throw std::runtime_error("SDL2 game controller API unavailable.");
    e.sdl.set_main_ready();
    if(e.sdl.init(SDL_INIT_GAMECONTROLLER)!=0)throw e.sdl.failure("SDL2 game controller initialization failed");
    e.gamepads_active=true;return true;
}
bool gamepads_close(){
    auto& e=engine();std::lock_guard lock(e.mutex);Engine::require_gamepad_owner();
    if(!e.gamepads_active)return false;
    e.close_gamepads();return true;
}
GamepadSnapshot gamepads_poll(){
    auto& e=engine();std::lock_guard lock(e.mutex);Engine::require_gamepad_owner();
    if(!e.gamepads_active)throw std::runtime_error("Open game controllers before polling.");
    return e.poll_gamepads();
}
Handle canvas(int w,int h) { auto& e=engine(); std::lock_guard lock(e.mutex); return e.create(w,h); }
CanvasSize canvas_size(Handle id){
    auto& e=engine();std::lock_guard lock(e.mutex);const auto& c=e.get(id);
    return {c.width,c.height};
}
bool resize_canvas(Handle id,int w,int h,bool preserve){
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    if(c.window)throw std::runtime_error("Only headless canvases can be resized.");
    return e.resize_surface(c,w,h,preserve);
}
CanvasResources canvas_resources(){
    auto& e=engine();std::lock_guard lock(e.mutex);
    CanvasResources stats{e.canvases.size(),0,0};
    for(const auto& [_,c]:e.canvases){
        stats.pixel_bytes+=c.pixels.capacity()*sizeof(Color);
        stats.depth_bytes+=c.depth.capacity()*sizeof(float);
    }
    return stats;
}
Handle open_window(const std::string& title,int w,int h,bool resizable){return open_window(title,w,h,resizable,RendererMode::Automatic);}
Handle open_window(const std::string& title,int w,int h,bool resizable,RendererMode mode) {
    Uint32 flags=0;
    switch(mode){
        case RendererMode::Automatic:flags=SDL_RENDERER_ACCELERATED|SDL_RENDERER_PRESENTVSYNC;break;
        case RendererMode::Software:flags=SDL_RENDERER_SOFTWARE;break;
        case RendererMode::Accelerated:flags=SDL_RENDERER_ACCELERATED;break;
        case RendererMode::AcceleratedVsync:flags=SDL_RENDERER_ACCELERATED|SDL_RENDERER_PRESENTVSYNC;break;
        default:throw std::runtime_error("Unknown renderer mode.");
    }
    auto& e=engine(); std::lock_guard lock(e.mutex);
    if (std::this_thread::get_id()!=main_thread) throw std::runtime_error("Create a window on Raven's main thread.");
    if (e.window_count>=max_graphics_windows) throw std::runtime_error("Graphics window capacity exceeded.");
    if (!e.sdl.load()) throw std::runtime_error("SDL2 is unavailable. Install SDL2 or set RAVEN_SDL2_LIBRARY.");
    if(e.window_count&&(!e.sdl.keyboard_focus||!e.sdl.mouse_focus))
        throw std::runtime_error("SDL2 multi-window focus queries are unavailable.");
    if(resizable&&(!e.sdl.get_window_size||!e.sdl.set_window_size||!e.sdl.set_window_maximum_size))
        throw std::runtime_error("SDL2 resizable windows are unavailable.");
    auto id=e.create(w,h);
    auto& c=e.get(id);
    try {
        if(!e.video){
            e.sdl.set_main_ready();
            if (e.sdl.init(SDL_INIT_VIDEO)!=0) throw e.sdl.failure("SDL2 video initialization failed");
            e.video=true;
        }
        c.window=e.sdl.create_window(title.c_str(),SDL_WINDOWPOS_CENTERED,SDL_WINDOWPOS_CENTERED,w,h,SDL_WINDOW_SHOWN|(resizable?SDL_WINDOW_RESIZABLE:0));
        if (!c.window) throw e.sdl.failure("SDL2 window creation failed");
        ++e.window_count;c.native_id=e.sdl.window_id(c.window);c.resizable=resizable;
        if(!c.native_id)throw e.sdl.failure("SDL2 window ID query failed");
        if(e.window_count>1)e.multiwindow=true;
        if(resizable)e.sdl.set_window_maximum_size(c.window,4096,4096);
        if(e.multiwindow)e.sync_text_input();else{e.sdl.stop_text_input();e.text_active=false;}
        c.renderer=e.sdl.create_renderer(c.window,-1,flags);
        if(!c.renderer&&mode==RendererMode::Automatic)c.renderer=e.sdl.create_renderer(c.window,-1,SDL_RENDERER_SOFTWARE);
        if (!c.renderer) throw e.sdl.failure("SDL2 renderer creation failed");
        c.texture=e.sdl.create_texture(c.renderer,rgba32(),SDL_TEXTUREACCESS_STREAMING,w,h);
        if (!c.texture) throw e.sdl.failure("SDL2 texture creation failed");
        return id;
    } catch (...) {
        e.destroy(c); e.total_pixels-=c.pixels.size(); e.canvases.erase(id); throw;
    }
}
RendererInfo renderer_info(Handle id){
    auto& e=engine();std::lock_guard lock(e.mutex);const auto& c=e.get(id);
    RendererInfo result;result.window=c.window!=nullptr;
    if(!c.renderer||!e.sdl.get_renderer_info)return result;
    if(std::this_thread::get_id()!=main_thread)throw std::runtime_error("Query a native renderer on Raven's main thread.");
    detail::Sdl2RendererInfo raw{};
    if(e.sdl.get_renderer_info(c.renderer,&raw)!=0)return result;
    result.available=true;if(raw.name)result.name=raw.name;
    result.software=(raw.flags&SDL_RENDERER_SOFTWARE)!=0;result.accelerated=(raw.flags&SDL_RENDERER_ACCELERATED)!=0;
    result.vsync=(raw.flags&SDL_RENDERER_PRESENTVSYNC)!=0;result.target_texture=(raw.flags&SDL_RENDERER_TARGETTEXTURE)!=0;
    result.max_texture_width=raw.max_texture_width;result.max_texture_height=raw.max_texture_height;
    return result;
}
void request_window_size(Handle id,int w,int h){
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    if(!c.window||!c.resizable)throw std::runtime_error("Window size requests require a resizable window.");
    e.checked_resize(c,w,h);
    e.sdl.set_window_size(c.window,w,h);
}
void close(Handle id) {
    auto& e=engine(); std::lock_guard lock(e.mutex); auto& c=e.get(id);
    e.destroy(c); e.total_pixels-=c.pixels.size(); e.canvases.erase(id);
}
void clear(Handle id,Color color) {
    auto& e=engine(); std::lock_guard lock(e.mutex); auto& c=e.get_write(id); std::fill(c.pixels.begin(),c.pixels.end(),color);
    c.reset_depth();
}
void pixel(Handle id,int x,int y,Color color) {
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    if(x<0||y<0||x>=c.width||y>=c.height)return;
    c.set(x,y,color);c.mark_ui(UiDamage{x,y,1,1});
}
Color get_pixel(Handle id,int x,int y) {
    auto& e=engine(); std::lock_guard lock(e.mutex); auto& c=e.get(id);
    if (x<0||y<0||x>=c.width||y>=c.height) throw std::runtime_error("Pixel is outside canvas.");
    return c.pixels[static_cast<std::size_t>(y)*c.width+x];
}
namespace {
void fill_rect(Canvas& c,int x,int y,int w,int h,Color color) {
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
std::optional<UiDamage> clipped_rectangle(const Canvas& c,int x,int y,int w,int h){
    const int x0=std::max(x,0),y0=std::max(y,0);
    const auto x1=std::min<std::int64_t>(c.width,static_cast<std::int64_t>(x)+w);
    const auto y1=std::min<std::int64_t>(c.height,static_cast<std::int64_t>(y)+h);
    if(x0>=x1||y0>=y1)return std::nullopt;
    return UiDamage{x0,y0,static_cast<int>(x1-x0),static_cast<int>(y1-y0)};
}
}
void rectangle(Handle id,int x,int y,int w,int h,Color color) {
    if(w<0||h<0)throw std::runtime_error("Rectangle dimensions must be nonnegative.");
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    const auto region=clipped_rectangle(c,x,y,w,h);if(!region)return;
    fill_rect(c,region->x,region->y,region->width,region->height,color);c.mark_ui(*region);
}
std::size_t rectangle_batch(Handle id,std::span<const RectangleCommand> commands){
    if(commands.size()>max_rectangle_commands)throw std::runtime_error("Rectangle batch exceeds 65536 commands.");
    for(const auto& command:commands)if(command.width<0||command.height<0)
        throw std::runtime_error("Rectangle dimensions must be nonnegative.");
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    // Budget actual clipped writes, including repeated/overlapping rectangles.
    // Validate the entire batch before filling; no temporary canvas or region
    // array is required. Preserve each visible scalar write's damage/revision.
    std::uint64_t total=0,wide_area=0;
    int left=c.width,right=0,top=c.height,bottom=0;
    for(const auto& command:commands)if(const auto region=clipped_rectangle(c,command.x,command.y,command.width,command.height)){
        const auto area=static_cast<std::uint64_t>(region->width)*static_cast<std::uint64_t>(region->height);
        if(area>max_rectangle_batch_pixels-total)throw std::runtime_error("Rectangle batch exceeds visible pixel work capacity.");
        total+=area;
        if(region->width>=32)wide_area+=area;
        left=std::min(left,region->x);right=std::max(right,region->x+region->width);
        top=std::min(top,region->y);bottom=std::max(bottom,region->y+region->height);
    }
    // Replacement writes are independent of previous pixel contents. At high
    // overdraw, resolve their last writer in reverse order with bounded scratch.
    // Preserve original visible-write damage/revision order separately.
    // A word-aligned bounding box also permits concentrated damage on a
    // larger canvas without allocating scratch for untouched pixels.
    const auto word_origin=static_cast<std::size_t>(left)/64;
    const auto words=total ? (static_cast<std::size_t>(right)+63)/64-word_origin : 0;
    const auto scratch_words=total ? words*static_cast<std::size_t>(bottom-top) : 0;
    const auto bounds_area=total ? static_cast<std::uint64_t>(right-left)*static_cast<std::uint64_t>(bottom-top) : 0;
    std::vector<std::uint64_t> coverage;
    if(total && total>=4ull*bounds_area && wide_area>=total-total/4 && scratch_words<=16384){
        try{coverage.resize(scratch_words);}catch(const std::bad_alloc&){}
    }
    if(!coverage.empty()){
        constexpr auto all=~std::uint64_t{0};
        for(auto it=commands.rbegin();it!=commands.rend();++it){
            const auto region=clipped_rectangle(c,it->x,it->y,it->width,it->height);
            if(!region)continue;
            const auto first=static_cast<std::size_t>(region->x),last=first+region->width-1;
            const auto w0=first/64,w1=last/64;
            for(int y=region->y;y<region->y+region->height;++y){
                auto* bits=coverage.data()+static_cast<std::size_t>(y-top)*words;
                auto* pixels=c.pixels.data()+static_cast<std::size_t>(y)*c.width;
                for(std::size_t i=w0;i<=w1;++i){
                    auto mask=all;
                    if(i==w0)mask&=all<<(first%64);
                    if(i==w1)mask&=all>>(63-last%64);
                    auto unseen=mask&~bits[i-word_origin];
                    if(!unseen)continue;
                    bits[i-word_origin]|=unseen;
                    while(unseen){
                        const auto start=static_cast<unsigned>(std::countr_zero(unseen));
                        const auto len=static_cast<unsigned>(std::countr_one(unseen>>start));
                        std::fill_n(pixels+i*64+start,len,it->color);
                        const auto run=len==64?all:((std::uint64_t{1}<<len)-1)<<start;
                        unseen&=~run;
                    }
                }
            }
        }
        std::size_t count=0;
        for(const auto& command:commands)if(const auto region=clipped_rectangle(c,command.x,command.y,command.width,command.height)){
            c.mark_ui(*region);++count;
        }
        return count;
    }
    std::size_t count=0;
    for(const auto& command:commands)if(const auto region=clipped_rectangle(c,command.x,command.y,command.width,command.height)){
        fill_rect(c,region->x,region->y,region->width,region->height,command.color);c.mark_ui(*region);++count;
    }
    return count;
}
void rounded_rectangle(Handle id,int x,int y,int w,int h,int radius,Color color) {
    if(w<1||h<1||w>4096||h>4096||radius<0||radius>4096)
        throw std::runtime_error("Rounded rectangle dimensions or radius outside bounds.");
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    radius=std::min({radius,w/2,h/2});
    const auto right=static_cast<std::int64_t>(x)+w,bottom=static_cast<std::int64_t>(y)+h;
    const int y0=std::max(y,0),y1=static_cast<int>(std::min<std::int64_t>(c.height,bottom));
    if(y0>=y1||right<=0||x>=c.width)return;
    int min_x=c.width,max_x=0,min_y=c.height,max_y=0;
    const int twice_radius=2*radius,radius_sq=twice_radius*twice_radius;
    for(int yy=y0;yy<y1;++yy) {
        const int local_y=yy-y;
        const int mirrored_y=std::min(local_y,h-1-local_y);
        int inset=0;
        if(mirrored_y<radius) {
            const int dy=twice_radius-(2*mirrored_y+1);
            // Exact integer circle inequality for pixel centers. Binary search
            // the first included pixel; fill one contiguous span per row.
            int lo=0,hi=radius;
            while(lo<hi) {
                const int mid=lo+(hi-lo)/2,dx=twice_radius-(2*mid+1);
                if(dx*dx+dy*dy<=radius_sq)hi=mid;else lo=mid+1;
            }
            inset=lo;
        }
        const auto left=static_cast<std::int64_t>(x)+inset,end=right-inset;
        const int begin=static_cast<int>(std::max<std::int64_t>(left,0));
        const int finish=static_cast<int>(std::min<std::int64_t>(end,c.width));
        if(begin>=finish)continue;
        auto row=c.pixels.begin()+static_cast<std::size_t>(yy)*c.width;
        std::fill(row+begin,row+finish,color);
        min_x=std::min(min_x,begin);max_x=std::max(max_x,finish);
        min_y=std::min(min_y,yy);max_y=std::max(max_y,yy+1);
    }
    if(min_x<max_x)c.mark_ui(UiDamage{min_x,min_y,max_x-min_x,max_y-min_y});
}
void ellipse(Handle id,int x,int y,int w,int h,Color color) {
    if(w<1||h<1||w>4096||h>4096)throw std::runtime_error("Ellipse dimensions must be 1..4096.");
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    const auto right=static_cast<std::int64_t>(x)+w,bottom=static_cast<std::int64_t>(y)+h;
    const int y0=std::max(y,0),y1=static_cast<int>(std::min<std::int64_t>(c.height,bottom));
    if(y0>=y1||right<=0||x>=c.width)return;
    // (2*x+1-w)^2*h^2 + (2*y+1-h)^2*w^2 <= w^2*h^2.
    // All intermediate values are bounded below 2^50 at the size limit.
    const auto ww=static_cast<std::int64_t>(w)*w,hh=static_cast<std::int64_t>(h)*h,limit=ww*hh;
    int min_x=c.width,max_x=0,min_y=c.height,max_y=0;
    for(int yy=y0;yy<y1;++yy){
        const auto dy=static_cast<std::int64_t>(2*(yy-y)+1-h);
        const auto remaining=limit-dy*dy*ww;
        int lo=0,hi=(w+1)/2;
        while(lo<hi){
            const int mid=lo+(hi-lo)/2;
            const auto dx=static_cast<std::int64_t>(w-(2*mid+1));
            if(dx*dx*hh<=remaining)hi=mid;else lo=mid+1;
        }
        if(2*lo>=w)continue;
        const int begin=static_cast<int>(std::max<std::int64_t>(0,static_cast<std::int64_t>(x)+lo));
        const int finish=static_cast<int>(std::min<std::int64_t>(c.width,right-lo));
        if(begin>=finish)continue;
        auto row=c.pixels.begin()+static_cast<std::size_t>(yy)*c.width;
        std::fill(row+begin,row+finish,color);
        min_x=std::min(min_x,begin);max_x=std::max(max_x,finish);
        min_y=std::min(min_y,yy);max_y=std::max(max_y,yy+1);
    }
    if(min_x<max_x)c.mark_ui(UiDamage{min_x,min_y,max_x-min_x,max_y-min_y});
}
void line(Handle id,int ax,int ay,int bx,int by,Color color) {
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    double x0=ax,y0=ay,x1=bx,y1=by;
    if(!clip(x0,y0,x1,y1,c.width,c.height))return;
    int x=std::clamp(static_cast<int>(std::lround(x0)),0,c.width-1);
    int y=std::clamp(static_cast<int>(std::lround(y0)),0,c.height-1);
    const int end_x=std::clamp(static_cast<int>(std::lround(x1)),0,c.width-1);
    const int end_y=std::clamp(static_cast<int>(std::lround(y1)),0,c.height-1);
    const int dx=std::abs(end_x-x),dy=-std::abs(end_y-y),sx=x<end_x?1:-1,sy=y<end_y?1:-1;
    c.mark_ui(UiDamage{std::min(x,end_x),std::min(y,end_y),dx+1,1-dy});
    int err=dx+dy;
    for(;;){c.set(x,y,color);if(x==end_x&&y==end_y)break;const int twice=2*err;if(twice>=dy){err+=dy;x+=sx;}if(twice<=dx){err+=dx;y+=sy;}}
}
void present(Handle id) {
    auto& e=engine(); std::lock_guard lock(e.mutex); auto& c=e.get(id);
    if(!c.window)return;
    if(c.recreate_texture){
        auto* replacement=e.sdl.create_texture(c.renderer,rgba32(),SDL_TEXTUREACCESS_STREAMING,c.width,c.height);
        if(!replacement)throw e.sdl.failure("SDL2 texture recreation failed");
        if(c.texture)e.sdl.destroy_texture(c.texture);
        c.texture=replacement;c.recreate_texture=false;c.full_upload=true;c.upload_damage.reset();
    }
    const bool full=c.full_upload;
    const auto regions=c.upload_damage.regions();
    std::uint64_t uploaded=0,rectangles=0;
    int upload_result=0;
    if(full){
        upload_result=e.sdl.update_texture(c.texture,nullptr,c.pixels.data(),c.width*4);
        uploaded=static_cast<std::uint64_t>(c.width)*c.height;rectangles=1;
    }else for(const auto& region:regions){
        const auto offset=static_cast<std::size_t>(region.y)*c.width+region.x;
        // Each subrectangle uses the complete source canvas pitch.
        upload_result=e.sdl.update_texture(c.texture,&region,c.pixels.data()+offset,c.width*4);
        if(upload_result!=0)break; // all regions remain pending for retry
        uploaded+=static_cast<std::uint64_t>(region.width)*region.height;++rectangles;
    }
    if(upload_result!=0||e.sdl.render_clear(c.renderer)!=0||e.sdl.render_copy(c.renderer,c.texture,nullptr,nullptr)!=0)
        throw e.sdl.failure("SDL2 frame presentation failed");
    e.sdl.render_present(c.renderer);
    c.full_upload=false;c.upload_damage.reset();
    ++c.upload_stats.frames;
    if(full)++c.upload_stats.full_uploads;
    else if(rectangles)++c.upload_stats.partial_uploads;
    else ++c.upload_stats.skipped_uploads;
    c.upload_stats.last_upload_pixels=uploaded;c.upload_stats.uploaded_pixels+=uploaded;
    c.upload_stats.last_upload_rectangles=rectangles;
}
PresentStats present_stats(Handle id){
    auto& e=engine();std::lock_guard lock(e.mutex);return e.get(id).upload_stats;
}
void text_input(Handle id,bool enabled){
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    if(!c.window)throw std::runtime_error("Text input requires a window.");
    if(c.text_enabled==enabled)return;
    if(e.multiwindow){
        e.collect_multi(c);
        // Only discard committed text queued for this window at the mode
        // boundary. Other windows can still consume their queued text.
        std::erase_if(c.pending_events,[](const auto& event){return event.type()==detail::sdl_textinput;});
        c.text_enabled=enabled;e.sync_text_input();
    }else{
        if(enabled)e.sdl.start_text_input();else e.sdl.stop_text_input();
        c.text_enabled=enabled;e.text_active=enabled;
        e.sdl.flush_events(detail::sdl_textinput,detail::sdl_textinput);
    }
}
void ordered_ui_input(Handle id,bool enabled){
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    if(!c.window)throw std::runtime_error("Ordered UI input requires a window.");
    if(!enabled&&c.drag_pressed){c.drag_pressed=false;c.drag_cancel_pending=true;}
    c.ordered_ui=enabled;
}
void ordered_wheel_input(Handle id,bool enabled){
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    if(!c.window)throw std::runtime_error("Ordered wheel input requires a window.");
    c.wheel_events=enabled;
}
void ordered_drag_input(Handle id,bool enabled){
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    if(!c.window)throw std::runtime_error("Ordered drag input requires a window.");
    if(!enabled&&c.drag_pressed){c.drag_pressed=false;c.drag_cancel_pending=true;}
    c.drag_events=enabled;
}
bool ordered_clipboard_input(Handle id,bool enabled){
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    if(!c.window)throw std::runtime_error("Clipboard input requires a window.");
    const bool available=e.sdl.get_clipboard_text&&e.sdl.set_clipboard_text;
    c.clipboard_events=enabled&&available;
    return available;
}
bool ui_clipboard_write(Handle id,std::string_view value){
    if(value.empty()||value.size()>256||!detail::single_line_utf8(value))return false;
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    if(!c.window||!c.ordered_ui||!c.clipboard_events||!e.sdl.set_clipboard_text)return false;
    const std::string terminated(value);
    return e.sdl.set_clipboard_text(terminated.c_str())==0;
}
std::optional<std::string> ui_clipboard_read(Handle id){
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    if(!c.window||!c.ordered_ui||!c.clipboard_events||!e.sdl.get_clipboard_text)return std::nullopt;
    // SDL owns and allocates the OS data; bound Raven's retained content
    // and stop scanning at its first NUL (which SDL guarantees).
    auto* raw=e.sdl.get_clipboard_text();
    if(!raw)return std::nullopt;
    struct Guard {char* data;void (*release)(void*);~Guard(){release(data);}} guard{raw,e.sdl.free_memory};
    std::size_t length=0;
    while(length<=256&&raw[length])++length;
    if(!length||length>256)return std::nullopt;
    const std::string_view value(raw,length);
    if(!detail::single_line_utf8(value))return std::nullopt;
    return std::string(value);
}
void wait_ui_event(Handle id,int width,int height,int timeout_ms){
    if(timeout_ms<0||timeout_ms>1000)throw std::runtime_error("UI wait timeout requires 0..1000 milliseconds.");
    auto& e=engine();
    decltype(e.sdl.wait_event_timeout) wait=nullptr;
    {
        std::lock_guard lock(e.mutex);auto& c=e.get(id);
        if(!c.window||!c.ordered_ui||c.width!=width||c.height!=height)
            throw std::runtime_error("Native UI wait requires a matching window with ordered input enabled.");
        if(c.quit||!timeout_ms||!c.pending_events.empty()||c.pending_overflow||c.pending_exposed)return;
        if(e.multiwindow)for(const auto& [_,other]:e.canvases)
            if(other.window&&(!other.pending_events.empty()||other.pending_overflow||other.pending_exposed))return;
        wait=e.sdl.wait_event_timeout;
    }
    // Windows are restricted to the main/video thread, so no other thread
    // can destroy the window/SDL subsystem while this call waits. Don't
    // hold the graphics registry lock: workers may use headless canvases.
    if(!wait)throw std::runtime_error("SDL2 event waiting is unavailable.");
    // A null event pointer leaves the first event queued for the same
    // ordered, bounded poll below. Timeout and stale wakeups are harmless.
    wait(nullptr,timeout_ms);
}
static Input poll_internal(Handle id,bool ui_only,int width=0,int height=0) {
    auto& e=engine(); std::lock_guard lock(e.mutex); auto& c=e.get(id); Input result;
    if(ui_only&&(!c.window||!c.ordered_ui||c.width!=width||c.height!=height))
        throw std::runtime_error("Native UI poll requires a matching window with ordered input enabled.");
    result.width=c.width;result.height=c.height;
    if(!c.window)return result;
    const bool multi=e.multiwindow;
    if(multi)e.collect_multi(c);else{
        e.sdl.pump_events();
        c.quit=c.quit||e.sdl.has_event(SDL_QUIT_EVENT)!=0;
        if(e.sdl.has_event(SDL_RENDER_DEVICE_RESET_EVENT)){
            c.recreate_texture=true;c.full_upload=true;c.upload_damage.reset();result.exposed=true;
        }else if(e.sdl.has_event(SDL_RENDER_TARGETS_RESET_EVENT)){
            c.full_upload=true;c.upload_damage.reset();result.exposed=true;
        }
    }
    result.quit=c.quit;
    const bool mouse_focused=!multi||e.sdl.mouse_focus()==c.window;
    const bool keyboard_focused=!multi||e.sdl.keyboard_focus()==c.window;
    if(mouse_focused)result.mouse_buttons=e.sdl.mouse(&result.mouse_x,&result.mouse_y);
    else{result.mouse_x=c.last_mouse_x;result.mouse_y=c.last_mouse_y;}
    if(multi){
        result.exposed=result.exposed||c.pending_exposed;c.pending_exposed=false;
    }
    const bool routed_overflow=multi&&c.pending_overflow;
    if(multi)c.pending_overflow=false;
    result.left_press_x=result.left_release_x=result.mouse_x;
    result.left_press_y=result.left_release_y=result.mouse_y;
    int count=0;const auto* keys=keyboard_focused?e.sdl.keyboard(&count):nullptr;
    c.input.advance(keys,count,result.mouse_buttons);
    // Read input transitions before flushing irrelevant events. Limit each
    // poll even if another thread continuously posts synthetic SDL events.
    const auto window=c.native_id;
    std::array<detail::Sdl2Event,64> batch{};
    auto drain=[&](Uint32 first,Uint32 last,auto observe) {
        if(multi){
            if(!routed_overflow)for(const auto& event:c.pending_events)
                if(event.type()>=first&&event.type()<=last)observe(event);
            return;
        }
        for(int n=0;n<1024;++n){
            const int received=e.sdl.peep_events(batch.data(),static_cast<int>(batch.size()),
                                                 detail::sdl_getevent,first,last);
            if(received<0)throw e.sdl.failure("SDL2 event retrieval failed");
            if(received>static_cast<int>(batch.size()))throw std::runtime_error("Invalid SDL2 event count.");
            for(int i=0;i<received;++i){
                const auto& event=batch[static_cast<std::size_t>(i)];
                if(event.type()==detail::sdl_textediting_ext){
                    // GETEVENT transfers ownership even for another window.
                    // Composition is not yet rendered, but its allocated text
                    // must be released with SDL's allocator.
                    e.sdl.free_memory(event.extended_text());
                }else if(event.window_id()==0 || event.window_id()==window)observe(event);
            }
            if(received<static_cast<int>(batch.size()))return;
        }
        if(c.ordered_ui)result.ui_overflow=true;
    };
    // Old SDL versions do not include pointer coordinates in wheel events.
    // Prefer the last preceding queued motion/button, otherwise the poll snapshot.
    int event_mouse_x=result.mouse_x,event_mouse_y=result.mouse_y;
    auto append_ui=[&](UiAction action,int x=0,int y=0,std::string_view text={},int delta=0){
        if(!c.ordered_ui)return;
        if(result.ui_overflow)return;
        // Consecutive motion samples only need their final position. Never
        // coalesce across a focus change, edit, release or other event.
        if(action==UiAction::PointerMove&&!result.ui_events.empty()&&
           result.ui_events.back().action==UiAction::PointerMove){
            result.ui_events.back().x=x;result.ui_events.back().y=y;return;
        }
        if(result.ui_events.size()>=max_ui_events){result.ui_overflow=true;return;}
        result.ui_events.emplace_back(action,x,y,std::string(text),delta);
    };
    if(c.ordered_ui&&c.drag_cancel_pending){append_ui(UiAction::PointerCancel);c.drag_cancel_pending=false;}
    auto cancel_drag=[&]{
        if(c.drag_pressed){append_ui(UiAction::PointerCancel);c.drag_pressed=false;}
    };
    auto append_edit=[&](EditAction action,std::string_view text={},bool extend=false){
        const auto ordered=action==EditAction::Left?UiAction::VisualLeft:
                           action==EditAction::Right?UiAction::VisualRight:static_cast<UiAction>(action);
        const auto selected=action==EditAction::Left?UiAction::SelectVisualLeft:
                            action==EditAction::Right?UiAction::SelectVisualRight:
                            action==EditAction::Home?UiAction::SelectHome:UiAction::SelectEnd;
        append_ui(extend?selected:ordered,0,0,text);
        if(ui_only)return; // no redundant legacy edit collection
        if(result.text_events.size()>=max_text_events){result.text_overflow=true;return;}
        result.text_events.push_back({action,std::string(text)});
    };
    int event_width=c.width,event_height=c.height;
    bool geometry_changed=false;
    auto discard_geometry_prefix=[&]{
        geometry_changed=true;
        result.ui_events.clear();result.ui_overflow=false;
        result.text_events.clear();result.text_overflow=false;
        c.drag_pressed=false;
        // Cancel capture from a previously completed poll, even when no
        // press from the discarded prefix was seen by the UI tree.
        append_ui(UiAction::PointerCancel);
        event_mouse_x=result.mouse_x;event_mouse_y=result.mouse_y;
    };
    auto resize_event=[&](const auto& event){
        if(!c.resizable)return;
        const auto kind=event.window_event();
        if(kind==detail::sdl_close){c.quit=true;result.quit=true;cancel_drag();}
        if(kind==detail::sdl_shown||kind==detail::sdl_exposed||kind==detail::sdl_maximized||kind==detail::sdl_restored)
            result.exposed=true;
        if(kind!=detail::sdl_resized&&kind!=detail::sdl_size_changed)return;
        const auto w=event.window_width(),h=event.window_height();
        if(w==event_width&&h==event_height)return;
        event_width=w;event_height=h;discard_geometry_prefix();
    };
    auto keyboard_text=[&](const auto& event){
        if(event.type()==detail::sdl_textinput){
            const auto value=event.text();
            if(c.text_enabled&&!value.empty()&&detail::single_line_utf8(value))
                append_edit(EditAction::Insert,value);
            return;
        }
        if(event.type()!=detail::sdl_keydown&&event.type()!=detail::sdl_keyup)return;
        c.input.key_event(event.scancode(),event.type()==detail::sdl_keydown,event.key_repeat());
        if(event.type()!=detail::sdl_keydown)return;
        if(!event.key_repeat()){
            if(event.scancode()==43)append_ui((event.key_mod()&3u)?UiAction::TabBackward:UiAction::TabForward);
            else if(event.scancode()==40||event.scancode()==44||event.scancode()==88)append_ui(UiAction::Activate);
        }
        const auto mods=event.key_mod();const bool shift=(mods&3u)!=0;
        // Slider navigation is not text input. Up/Down and PageUp/PageDown
        // are always range-only; when IME is disabled, route the remaining
        // navigation keys without allowing edits to text fields.
        if(c.ordered_ui){
            switch(event.scancode()){
                case 81:append_ui(shift?UiAction::RangePageDecrease:UiAction::RangeDecrease);return;
                case 82:append_ui(shift?UiAction::RangePageIncrease:UiAction::RangeIncrease);return;
                case 78:append_ui(UiAction::RangePageDecrease);return;
                case 75:append_ui(UiAction::RangePageIncrease);return;
                default:break;
            }
            if(!c.text_enabled){
                switch(event.scancode()){
                    case 80:append_ui(shift?UiAction::RangePageDecrease:UiAction::RangeDecrease);return;
                    case 79:append_ui(shift?UiAction::RangePageIncrease:UiAction::RangeIncrease);return;
                    case 74:append_ui(UiAction::RangeMinimum);return;
                    case 77:append_ui(UiAction::RangeMaximum);return;
                    default:break;
                }
            }
        }
        if(!c.text_enabled)return;
        if(ui_only&&c.clipboard_events&&(mods&0x0cc0u)&&!(mods&0x0300u)&&
           (event.scancode()==6||event.scancode()==27||event.scancode()==25)){
            if(!event.key_repeat())append_ui(event.scancode()==6?UiAction::Copy:
                event.scancode()==27?UiAction::Cut:UiAction::Paste);
            return;
        }
        if(event.scancode()==4&&(mods&0x0cc0u)&&!(mods&0x0300u)){
            append_ui(UiAction::SelectAll);return;
        }
        switch(event.scancode()){
            case 42:append_edit(EditAction::Backspace);break;
            case 76:append_edit(EditAction::Delete);break;
            case 80:append_edit(EditAction::Left,{},shift);break;
            case 79:append_edit(EditAction::Right,{},shift);break;
            case 74:append_edit(EditAction::Home,{},shift);break;
            case 77:append_edit(EditAction::End,{},shift);break;
            default:break;
        }
    };
    auto buttons=[&](const auto& event){
        event_mouse_x=event.button_x();event_mouse_y=event.button_y();
        const bool down=event.type()==detail::sdl_buttondown;
        c.input.button_event(event.button(),down);
        if(event.button()==1){
            if(down){
                result.left_press_x=event.button_x();
                result.left_press_y=event.button_y();
                append_ui(UiAction::Press,event.button_x(),event.button_y());
                if(c.ordered_ui&&c.drag_events)c.drag_pressed=true;
            }else{
                result.left_release_x=event.button_x();
                result.left_release_y=event.button_y();
                if(c.ordered_ui&&c.drag_events&&c.drag_pressed){
                    append_ui(UiAction::PointerRelease,event.button_x(),event.button_y());
                    c.drag_pressed=false;
                }
            }
        }
    };
    if(c.ordered_ui){
        // One GETEVENT range preserves the physical order of focus changes,
        // committed text and editing keys, including same-timestamp events.
        drain((multi||ui_only||c.drag_events||c.resizable)?detail::sdl_windowevent:detail::sdl_keydown,c.wheel_events?detail::sdl_wheel:detail::sdl_buttonup,[&](const auto& event){
            if(event.type()==detail::sdl_buttondown||event.type()==detail::sdl_buttonup)buttons(event);
            else if(event.type()==detail::sdl_motion){
                event_mouse_x=event.motion_x();event_mouse_y=event.motion_y();
                if(c.drag_events&&c.drag_pressed){
                    if(event.motion_buttons()&detail::sdl_primary_mask)
                        append_ui(UiAction::PointerMove,event.motion_x(),event.motion_y());
                    else cancel_drag();
                }
            }else if(event.type()==detail::sdl_wheel&&c.wheel_events){
                double units=event.wheel_y();
                if(e.sdl.version.precise_wheel()){
                    const auto precise=event.wheel_precise_y();
                    if(std::isfinite(precise)&&(precise!=0||units==0))units=precise;
                }
                if(event.wheel_direction()==detail::sdl_wheel_flipped)units=-units;
                const auto delta=static_cast<int>(std::lround(std::clamp(-units*48.0,
                    -static_cast<double>(max_ui_scroll_delta),static_cast<double>(max_ui_scroll_delta))));
                if(delta)append_ui(UiAction::Wheel,
                    e.sdl.version.wheel_position()?event.wheel_mouse_x():event_mouse_x,
                    e.sdl.version.wheel_position()?event.wheel_mouse_y():event_mouse_y,{},delta);
            }else if(event.type()==detail::sdl_windowevent){
                const auto kind=event.window_event();
                resize_event(event);
                if(kind==detail::sdl_focus_lost)cancel_drag();
                if(multi&&kind==detail::sdl_leave)event_mouse_x=event_mouse_y=-1;
                if(ui_only||multi){
                    if(kind==detail::sdl_close){c.quit=true;result.quit=true;cancel_drag();}
                    if(kind==detail::sdl_shown||kind==detail::sdl_exposed||kind==detail::sdl_maximized||kind==detail::sdl_restored)
                        result.exposed=true;
                }
            }else keyboard_text(event);
        });
        if(result.ui_overflow)c.drag_pressed=false;
    }else{
        if(multi)drain(detail::sdl_windowevent,detail::sdl_wheel,[&](const auto& event){
            if(event.type()==detail::sdl_windowevent){
                resize_event(event);
                if(event.window_event()==detail::sdl_leave)event_mouse_x=event_mouse_y=-1;
            }else if(event.type()==detail::sdl_motion){
                event_mouse_x=event.motion_x();event_mouse_y=event.motion_y();
            }else if(event.type()==detail::sdl_buttondown||event.type()==detail::sdl_buttonup)buttons(event);
            else keyboard_text(event);
        });else{
            if(c.resizable)drain(detail::sdl_windowevent,detail::sdl_windowevent,resize_event);
            drain(detail::sdl_keydown,detail::sdl_textinput,keyboard_text);
            drain(detail::sdl_buttondown,detail::sdl_buttonup,buttons);
        }
    }
    if(c.resizable){
        int w=0,h=0;e.sdl.get_window_size(c.window,&w,&h);
        // Events may be coalesced, absent, or stale. Only SDL's actual
        // size can be committed; suffixes with ambiguous geometry are unsafe.
        if(w!=event_width||h!=event_height)discard_geometry_prefix();
        if(w>0&&h>0&&(w!=c.width||h!=c.height)){
            try {
                result.resized=e.resize_surface(c,w,h,false);
                result.exposed=true;
            }catch(const std::runtime_error&){
                result.resize_blocked=true;
            }catch(const std::bad_alloc&){
                result.resize_blocked=true;
            }
            if(result.resize_blocked){
                discard_geometry_prefix();
                // Best effort native rollback. If the platform refuses,
                // subsequent polls retry and still report the old canvas.
                e.sdl.set_window_size(c.window,c.width,c.height);
            }
        }else if(w<=0||h<=0)discard_geometry_prefix();
        if(geometry_changed){
            // Legacy edge snapshots cannot distinguish geometry epochs.
            c.input.pressed_buttons=c.input.released_buttons=0;
            c.input.pressed_keys.reset();c.input.released_keys.reset();
            result.text_events.clear();result.text_overflow=false;
            result.left_press_x=result.left_release_x=result.mouse_x;
            result.left_press_y=result.left_release_y=result.mouse_y;
        }
        result.width=c.width;result.height=c.height;
    }
    if(multi){
        c.pending_events.clear();
        if(!mouse_focused){result.mouse_x=event_mouse_x;result.mouse_y=event_mouse_y;}
        c.last_mouse_x=result.mouse_x;c.last_mouse_y=result.mouse_y;
        if(routed_overflow){
            // Do not deliver an ambiguous partial queue. Snapshot queries
            // remain current; cancel ordered gestures and report overflow.
            result.ui_events.clear();result.text_events.clear();
            if(!mouse_focused){result.mouse_x=result.mouse_y=-1;c.last_mouse_x=c.last_mouse_y=-1;}
            result.ui_overflow=c.ordered_ui;result.text_overflow=!ui_only&&c.text_enabled;
            c.drag_pressed=false;c.input.pressed_buttons=c.input.released_buttons=0;
            c.input.pressed_keys.reset();c.input.released_keys.reset();
        }
    }else{
        c.last_mouse_x=result.mouse_x;c.last_mouse_y=result.mouse_y;
        e.sdl.flush_events(0,0xffff);
    }
    result.mouse_pressed=c.input.mouse_pressed();result.mouse_released=c.input.mouse_released();
    return result;
}
Input poll(Handle id){return poll_internal(id,false);}
Input poll_ui(Handle id,int width,int height){return poll_internal(id,true,width,height);}
namespace {
bool key_query(Handle id,const std::string& name,bool (detail::InputTracker::*query)(int) const) {
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    if(!c.window)return false;
    const int code=e.sdl.scancode_from_name(name.c_str());
    return (c.input.*query)(code);
}
// Decode one UTF-8 scalar. Non-ASCII scalars map to '?' because the
// built-in bitmap font is intentionally ASCII-only; malformed bytes
// consume one byte so invalid sequences cannot swallow ASCII text.
char glyph_at(std::string_view text,std::size_t& pos) {
    const auto first=static_cast<unsigned char>(text[pos++]);
    if(first<128)return static_cast<char>(first);
    int extra=0;std::uint32_t cp=0,min=0;
    if(first>=0xc2&&first<=0xdf){extra=1;cp=first&0x1f;min=0x80;}
    else if(first>=0xe0&&first<=0xef){extra=2;cp=first&0x0f;min=0x800;}
    else if(first>=0xf0&&first<=0xf4){extra=3;cp=first&0x07;min=0x10000;}
    else return '?';
    if(text.size()-pos<static_cast<std::size_t>(extra))return '?';
    for(int i=0;i<extra;++i){
        const auto c=static_cast<unsigned char>(text[pos+i]);
        if((c&0xc0)!=0x80)return '?';
        cp=(cp<<6)|(c&0x3f);
    }
    if(cp<min||cp>0x10ffff||(cp>=0xd800&&cp<=0xdfff))return '?';
    pos+=extra;return '?';
}
template<class Draw>
TextSize layout_text(std::string_view str,int scale,Draw draw) {
    if(scale<1||scale>64)throw std::runtime_error("Text scale must be 1..64.");
    if(str.size()>65536)throw std::runtime_error("Text exceeds 65536 bytes.");
    if(str.empty())return {0,0};
    int col=0,row=0,width=0;
    for(std::size_t pos=0;pos<str.size();){
        char ch=glyph_at(str,pos);
        if(ch=='\r'||ch=='\n'){
            if(ch=='\r'&&pos<str.size()&&str[pos]=='\n')++pos;
            width=std::max(width,col);col=0;++row;continue;
        }
        if(ch=='\t'){col=(col/4+1)*4;continue;}
        if(ch<' '||ch>'~')ch='?';
        draw(ch,col*6*scale,row*8*scale);
        ++col;
    }
    return {std::max(width,col)*6*scale,(row+1)*8*scale};
}
}
bool key_down(Handle id,const std::string& name) {
    return key_query(id,name,&detail::InputTracker::down);
}
bool key_pressed(Handle id,const std::string& name) {
    return key_query(id,name,&detail::InputTracker::pressed);
}
bool key_released(Handle id,const std::string& name) {
    return key_query(id,name,&detail::InputTracker::released);
}
TextSize text_size(std::string_view str,int scale) {
    return layout_text(str,scale,[](char,int,int){});
}
namespace {
// Scope guard records writes even if a later optional font glyph throws.
// The existing retained-UI raster helpers instantiate the untracked path.
struct TextDamage {
    Canvas& canvas;
    int x0,y0,x1=0,y1=0;
    explicit TextDamage(Canvas& c):canvas(c),x0(c.width),y0(c.height){}
    void include(int l,int t,int r,int b) noexcept {
        x0=std::min(x0,l);y0=std::min(y0,t);x1=std::max(x1,r);y1=std::max(y1,b);
    }
    ~TextDamage(){if(x0<x1&&y0<y1)canvas.mark_ui(UiDamage{x0,y0,x1-x0,y1-y0});}
};
template<bool TrackDamage=false>
void text_clipped(Canvas& c,int x,int y,std::string_view str,int scale,Color color,
                  int clip_x0,int clip_y0,int clip_x1,int clip_y1,TextDamage* damage=nullptr) {
    layout_text(str,scale,[&](char ch,int dx,int dy){
        const std::int64_t gx=static_cast<std::int64_t>(x)+dx,gy=static_cast<std::int64_t>(y)+dy;
        if(gx>=clip_x1||gy>=clip_y1||gx+5*scale<=clip_x0||gy+7*scale<=clip_y0)return;
        const auto& rows=detail::font5x7[static_cast<unsigned char>(ch)-32];
        for(int r=0;r<7;++r)for(int q=0;q<5;++q){
            if(!(rows[r]&(1<<(4-q))))continue;
            const auto ax=gx+q*scale,ay=gy+r*scale;
            const auto x0=std::max<std::int64_t>(clip_x0,ax),y0=std::max<std::int64_t>(clip_y0,ay);
            const auto x1=std::min<std::int64_t>(clip_x1,ax+scale),y1=std::min<std::int64_t>(clip_y1,ay+scale);
            if(x0>=x1||y0>=y1)continue;
            if constexpr(TrackDamage)damage->include(static_cast<int>(x0),static_cast<int>(y0),static_cast<int>(x1),static_cast<int>(y1));
            for(auto yy=y0;yy<y1;++yy){
                auto first=c.pixels.begin()+static_cast<std::size_t>(yy)*c.width+x0;
                std::fill(first,first+(x1-x0),color);
            }
        }
    });
}
template<bool TrackDamage=false>
void font_text_clipped(Canvas& c,font::Handle font_id,int x,int y,std::string_view str,Color color,
                       int clip_x0,int clip_y0,int clip_x1,int clip_y1,TextDamage* damage=nullptr){
    font::layout(font_id,str,[&](font::GlyphView glyph){
        const auto gx=static_cast<std::int64_t>(x)+glyph.x,gy=static_cast<std::int64_t>(y)+glyph.y;
        const auto x0=std::max<std::int64_t>(clip_x0,gx),y0=std::max<std::int64_t>(clip_y0,gy);
        const auto x1=std::min<std::int64_t>(clip_x1,gx+glyph.width),y1=std::min<std::int64_t>(clip_y1,gy+glyph.height);
        [[maybe_unused]] bool wrote=false;
        for(auto yy=y0;yy<y1;++yy)for(auto xx=x0;xx<x1;++xx){
            const auto coverage=glyph.mask[static_cast<std::size_t>(yy-gy)*glyph.width+static_cast<std::size_t>(xx-gx)];
            if(!coverage)continue;
            if constexpr(TrackDamage)wrote=true;
            auto& dest=c.pixels[static_cast<std::size_t>(yy)*c.width+static_cast<std::size_t>(xx)];
            const int alpha=(coverage*color.a+127)/255;
            if(alpha==255){dest={color.r,color.g,color.b,255};continue;}
            const auto mix=[alpha](int source,int old){return static_cast<std::uint8_t>((source*alpha+old*(255-alpha)+127)/255);};
            dest={mix(color.r,dest.r),mix(color.g,dest.g),mix(color.b,dest.b),255};
        }
        if constexpr(TrackDamage)if(wrote)damage->include(static_cast<int>(x0),static_cast<int>(y0),static_cast<int>(x1),static_cast<int>(y1));
    });
}
}
void text(Handle id,int x,int y,std::string_view str,int scale,Color color) {
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);TextDamage damage(c);
    text_clipped<true>(c,x,y,str,scale,color,0,0,c.width,c.height,&damage);
}
void font_text(Handle id,font::Handle font_id,int x,int y,std::string_view str,Color color){
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);TextDamage damage(c);
    font_text_clipped<true>(c,font_id,x,y,str,color,0,0,c.width,c.height,&damage);
}
namespace {
constexpr std::uint64_t ui_filter_one=65536;
struct UiFilterAxis {int first,second;std::uint64_t fraction;};
// Map destination pixel centers to source texel centers. Clamp within
// the selected atlas region before choosing two neighboring texels.
UiFilterAxis ui_filter_axis(int offset,int dst_size,int src_size){
    const auto den=std::int64_t(2)*dst_size;
    const auto numerator=(std::int64_t(2)*offset+1)*src_size-dst_size;
    if(numerator<=0)return {0,0,0};
    if(numerator>=std::int64_t(src_size-1)*den)return {src_size-1,src_size-1,0};
    const auto first=static_cast<int>(numerator/den);
    const auto fraction=static_cast<std::uint64_t>(((numerator%den)*std::int64_t(ui_filter_one)+den/2)/den);
    return {first,first+1,fraction};
}
struct FilteredSample {std::uint64_t a,r,g,b;};
constexpr auto filter_den=ui_filter_one*ui_filter_one*255*255;
FilteredSample sample_filtered_image(const Canvas& source,UiImageRegion region,UiFilterAxis x,UiFilterAxis y){
    const auto* row0=source.pixels.data()+static_cast<std::size_t>(region.y+y.first)*source.width+region.x;
    const auto* row1=source.pixels.data()+static_cast<std::size_t>(region.y+y.second)*source.width+region.x;
    const std::array<Color,4> sample{row0[x.first],row0[x.second],row1[x.first],row1[x.second]};
    const std::array<std::uint64_t,4> weights{
        (ui_filter_one-x.fraction)*(ui_filter_one-y.fraction),x.fraction*(ui_filter_one-y.fraction),
        (ui_filter_one-x.fraction)*y.fraction,x.fraction*y.fraction};
    std::uint64_t a=0,r=0,g=0,b=0;
    for(std::size_t i=0;i<4;++i){
        const auto alpha=weights[i]*sample[i].a;a+=alpha;
        r+=alpha*sample[i].r;g+=alpha*sample[i].g;b+=alpha*sample[i].b;
    }
    return {a,r,g,b};
}
void blend_filtered_opaque(FilteredSample sample,std::uint8_t opacity,Color& dst){
    // Filter premultiplied channels before compositing. Invisible colored
    // texels do not contribute RGB, and UI paint remains opaque.
    const auto remain=filter_den-sample.a*opacity;
    const auto mix=[&](std::uint64_t premul,std::uint8_t old){
        return static_cast<std::uint8_t>((premul*opacity+remain*old+filter_den/2)/filter_den);
    };
    dst={mix(sample.r,dst.r),mix(sample.g,dst.g),mix(sample.b,dst.b),255};
}
void blend_filtered_ui_image(const Canvas& source,UiImageRegion region,UiFilterAxis x,UiFilterAxis y,
                             std::uint8_t opacity,Color& dst){
    blend_filtered_opaque(sample_filtered_image(source,region,x,y),opacity,dst);
}
UiImageRegion checked_image_region(const Canvas& source,UiImageRegion region){
    if(region==UiImageRegion{})return {0,0,source.width,source.height};
    if(region.x<0||region.y<0||region.width<=0||region.height<=0||
       region.x>source.width||region.y>source.height||
       region.width>source.width-region.x||region.height>source.height-region.y)
        throw std::runtime_error("UI image source region is outside the canvas.");
    return region;
}
}
std::uint64_t validate_ui_image_source(Handle id,UiImageRegion region){
    auto& e=engine();std::lock_guard lock(e.mutex);const auto& source=e.get(id);
    checked_image_region(source,region);return source.revision;
}
void query_ui_image_revisions(std::span<UiImagePaint> images){
    auto& e=engine();std::lock_guard lock(e.mutex);
    for(auto& image:images)image.revision=e.get(image.source).revision;
}
std::uint64_t canvas_revision(Handle id){
    auto& e=engine();std::lock_guard lock(e.mutex);return e.get(id).revision;
}
std::uint64_t validate_ui_canvas(Handle id,int width,int height){
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    if(width!=c.width||height!=c.height)throw std::runtime_error("UI viewport must match canvas dimensions.");
    return c.revision;
}
namespace {
void raster_rounded_ui(Canvas&,int,int,int,int,int,Color,int,int,int,int);
std::optional<std::uint64_t> paint_ui_impl(Handle id,int width,int height,Color background,int scale,std::span<const UiPaint> widgets,std::optional<UiDamage> damage,std::optional<std::uint64_t> expected,std::span<const UiDamage> clips,std::span<UiImagePaint> images,std::span<const UiDamage> multiple,std::span<const UiRoundedPaint> rounded){
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    if(width!=c.width||height!=c.height)throw std::runtime_error("UI viewport must match canvas dimensions.");
    if(scale<1||scale>4)throw std::runtime_error("UI text scale must be 1..4.");
    const bool partial=damage.has_value()||!multiple.empty();
    if(partial&&expected&&c.revision!=*expected)return std::nullopt;
    const auto single=damage.value_or(UiDamage{0,0,width,height});
    const auto regions=multiple.empty()?std::span<const UiDamage>(&single,1):multiple;
    if(regions.size()>8)throw std::runtime_error("UI region count exceeds eight.");
    for(const auto region:regions)if(region.x<0||region.y<0||region.x>width||region.y>height||
       region.width<0||region.height<0||region.width>width-region.x||region.height>height-region.y)
        throw std::runtime_error("Invalid UI damage rectangle.");
    // Explicit per-command scissors allow raw geometry outside the canvas,
    // preserving text centering, borders and range tracks while scrolling.
    // Legacy batches retain their strict on-canvas geometry contract.
    if(!clips.empty()&&clips.size()!=widgets.size())
        throw std::runtime_error("UI paint clip count must match commands.");
    for(const auto& clip:clips){
        if(clip.x<0||clip.y<0||clip.x>width||clip.y>height||
           clip.width<0||clip.height<0||clip.width>width-clip.x||clip.height>height-clip.y)
            throw std::runtime_error("Invalid UI paint clip.");
    }
    // Validate all input before modifying the destination.
    font::Handle last_font=0;
    for(const auto& p:widgets){
        const bool invalid_geometry=clips.empty()?
            (p.x<0||p.y<0||p.width<0||p.height<0||p.x>width||p.y>height||
             p.width>width-p.x||p.height>height-p.y):
            (p.x < -max_ui_geometry||p.y < -max_ui_geometry||p.x>max_ui_geometry||p.y>max_ui_geometry||
             p.width<0||p.height<0||p.width>max_ui_geometry||p.height>max_ui_geometry);
        const bool paragraph=p.text_align>=UiTextAlign::ParagraphLeft;
        if(invalid_geometry||p.text.size()>256||
           p.selection_begin>p.selection_end||p.selection_end>p.text.size()||
           p.text_align>UiTextAlign::ParagraphRight||
           (paragraph&&(!detail::paragraph_utf8(p.text)||p.fill||p.focus||p.checkbox||p.radio||p.tab||
                        p.disclosure||p.switch_control||p.range_kind!=UiRangeKind::None||p.range_value>1))||
           (p.text_align!=UiTextAlign::Left&&(p.caret>=0||p.selection_begin!=p.selection_end||p.text_scroll))||
           p.range_kind>UiRangeKind::SpinBox||p.range_value>ui_range_max||
           (p.radio&&(p.checkbox||p.tab||p.disclosure||p.caret>=0||p.selection_begin!=p.selection_end))||
           (p.tab&&(p.checkbox||p.disclosure||p.caret>=0||p.selection_begin!=p.selection_end))||
           (p.disclosure&&(p.checkbox||p.caret>=0||p.selection_begin!=p.selection_end))||
           (p.range_kind!=UiRangeKind::None&&(p.checkbox||p.radio||p.tab||p.disclosure||p.caret>=0||p.selection_begin!=p.selection_end))||
           (p.switch_control&&(p.checkbox||p.radio||p.tab||p.disclosure||p.range_kind!=UiRangeKind::None||
                              p.caret>=0||p.selection_begin!=p.selection_end))||
           p.text_scroll<0||p.text_scroll>1048576||(p.font&&!paragraph&&!detail::single_line_utf8(p.text)))
            throw std::runtime_error("Invalid UI paint command.");
        if(p.font&&p.selection_begin<p.selection_end&&
           (grapheme::at_or_after(p.text,p.selection_begin)!=p.selection_begin||
            grapheme::at_or_after(p.text,p.selection_end)!=p.selection_end))
            throw std::runtime_error("UI selection must align with grapheme boundaries.");
        if(p.font&&p.font!=last_font){font::validate(p.font);last_font=p.font;}
    }
    // Check every image before clearing even a single destination pixel.
    // Source/destination must be different; the same engine lock keeps
    // all sampled pixels and their recorded revisions consistent.
    std::size_t previous=0;bool first=true;
    for(auto& image:images){
        if(image.command>=widgets.size()||(!first&&image.command<=previous)||
           image.source==id||image.fit>UiImageFit::StretchSmooth)
            throw std::runtime_error("Invalid UI image paint command.");
        const auto& source=e.get(image.source);
        checked_image_region(source,image.region);
        image.revision=source.revision;previous=image.command;first=false;
    }
    std::size_t previous_rounded=0;bool first_rounded=true;
    for(const auto shape:rounded){
        if(shape.command>=widgets.size()||(!first_rounded&&shape.command<=previous_rounded)||
           (!shape.radius&&!shape.border_width)||shape.radius>64||shape.border_width>64||!widgets[shape.command].fill)
            throw std::runtime_error("Invalid rounded or bordered UI paint command.");
        const auto same=std::lower_bound(images.begin(),images.end(),shape.command,[](const UiImagePaint& image,std::size_t i){return image.command<i;});
        if(same!=images.end()&&same->command==shape.command)throw std::runtime_error("Rounded image paint is unsupported.");
        previous_rounded=shape.command;first_rounded=false;
    }
    bool marked=false;
    for(const auto region:regions){
    if(!region.width||!region.height)continue;
    if(!marked){c.mark_ui(partial?std::optional<UiDamage>{region}:std::nullopt);marked=true;}
    else if(!c.full_upload&&!c.upload_damage.add(region,width,height))c.full_upload=true;
    const int rx=region.x+region.width,ry=region.y+region.height;
    if(!partial){std::fill(c.pixels.begin(),c.pixels.end(),background);c.reset_depth();}
    else for(int y=region.y;y<ry;++y){
        const auto offset=static_cast<std::size_t>(y)*width+region.x;
        std::fill_n(c.pixels.begin()+offset,region.width,background);
        if(!c.depth.empty())std::fill_n(c.depth.begin()+offset,region.width,0.f);
    }
    font::Handle measured_font=0;int measured_line_height=0;
    std::size_t image_index=0,rounded_index=0;
    for(std::size_t i=0;i<widgets.size();++i){
        const auto& p=widgets[i];
        const UiImagePaint* image=nullptr;
        if(image_index<images.size()&&images[image_index].command==i)image=&images[image_index++];
        const UiRoundedPaint* shape=nullptr;
        if(rounded_index<rounded.size()&&rounded[rounded_index].command==i)shape=&rounded[rounded_index++];
        const int radius=shape?shape->radius:0,border_width=shape?shape->border_width:0;
        int cx0=std::max(p.x,region.x),cy0=std::max(p.y,region.y);
        int cx1=std::min(p.x+p.width,rx),cy1=std::min(p.y+p.height,ry);
        if(!clips.empty()){
            const auto clip=clips[i];
            cx0=std::max(cx0,clip.x);cy0=std::max(cy0,clip.y);
            cx1=std::min(cx1,clip.x+clip.width);cy1=std::min(cy1,clip.y+clip.height);
        }
        if(cx0>=cx1||cy0>=cy1)continue;
        const auto clipped_rect=[&](int x,int y,int w,int h,Color color){
            const int x0=std::max(x,cx0),y0=std::max(y,cy0);
            const int x1=std::min(x+w,cx1),y1=std::min(y+h,cy1);
            if(x0<x1&&y0<y1)fill_rect(c,x0,y0,x1-x0,y1-y0,color);
        };
        if(border_width){
            const int r=std::min({radius,p.width/2,p.height/2});
            const auto edge=p.focus?p.accent:shape->border;
            if(r)raster_rounded_ui(c,p.x,p.y,p.width,p.height,r,edge,cx0,cy0,cx1,cy1);
            else clipped_rect(p.x,p.y,p.width,p.height,edge);
            const int iw=p.width-2*border_width,ih=p.height-2*border_width;
            if(iw>0&&ih>0){
                const int ir=std::min({std::max(0,r-border_width),iw/2,ih/2});
                const int ix=p.x+border_width,iy=p.y+border_width;
                if(ir)raster_rounded_ui(c,ix,iy,iw,ih,ir,p.background,cx0,cy0,cx1,cy1);
                else clipped_rect(ix,iy,iw,ih,p.background);
            }
        }else if(radius){
            const int r=std::min({radius,p.width/2,p.height/2});
            if(p.focus&&r){
                raster_rounded_ui(c,p.x,p.y,p.width,p.height,r,p.accent,cx0,cy0,cx1,cy1);
                if(p.width>2&&p.height>2)raster_rounded_ui(c,p.x+1,p.y+1,p.width-2,p.height-2,r-1,p.background,cx0,cy0,cx1,cy1);
            }else if(r)raster_rounded_ui(c,p.x,p.y,p.width,p.height,r,p.background,cx0,cy0,cx1,cy1);
            else clipped_rect(p.x,p.y,p.width,p.height,p.background);
        }else if(p.fill)clipped_rect(p.x,p.y,p.width,p.height,p.background);
        if(image){
            // Sample in raw widget coordinates, then clip to the dirty
            // region/scroll scissors. No intermediate surface.
            const auto& source=e.get(image->source);
            const auto region=image->region.width?image->region:UiImageRegion{0,0,source.width,source.height};
            int iw=p.width,ih=p.height;
            if(image->fit==UiImageFit::Contain||image->fit==UiImageFit::ContainSmooth){
                if(static_cast<std::int64_t>(iw)*region.height>
                   static_cast<std::int64_t>(ih)*region.width)
                    iw=std::max(1,static_cast<int>(static_cast<std::int64_t>(ih)*region.width/region.height));
                else ih=std::max(1,static_cast<int>(static_cast<std::int64_t>(iw)*region.height/region.width));
            }
            const int ix=p.x+(p.width-iw)/2,iy=p.y+(p.height-ih)/2;
            const int x0=std::max(ix,cx0),x1=std::min(ix+iw,cx1);
            const int y0=std::max(iy,cy0),y1=std::min(iy+ih,cy1);
            const bool smooth=image->fit==UiImageFit::ContainSmooth||image->fit==UiImageFit::StretchSmooth;
            if(image->opacity&&smooth){
                for(int y=y0;y<y1;++y){
                    const auto sy=ui_filter_axis(y-iy,ih,region.height);
                    for(int x=x0;x<x1;++x){
                        const auto sx=ui_filter_axis(x-ix,iw,region.width);
                        blend_filtered_ui_image(source,region,sx,sy,image->opacity,c.pixels[static_cast<std::size_t>(y)*width+x]);
                    }
                }
            }else if(image->opacity)for(int y=y0;y<y1;++y){
                const auto sy=static_cast<std::size_t>(region.y+static_cast<std::int64_t>(y-iy)*region.height/ih);
                for(int x=x0;x<x1;++x){
                    const auto sx=static_cast<std::size_t>(region.x+static_cast<std::int64_t>(x-ix)*region.width/iw);
                    const auto src=source.pixels[sy*source.width+sx];
                    auto& dst=c.pixels[static_cast<std::size_t>(y)*width+x];
                    const int alpha=(image->opacity*src.a+127)/255;
                    if(alpha==255){dst={src.r,src.g,src.b,255};continue;}
                    const auto mix=[alpha](int a,int b){return static_cast<std::uint8_t>((a*alpha+b*(255-alpha)+127)/255);};
                    dst={mix(src.r,dst.r),mix(src.g,dst.g),mix(src.b,dst.b),255};
                }
            }
            continue;
        }
        if(p.focus&&!border_width&&(!radius||p.width<2||p.height<2)){
            clipped_rect(p.x,p.y,p.width,1,p.accent);
            clipped_rect(p.x,p.y+p.height-1,p.width,1,p.accent);
            clipped_rect(p.x,p.y,1,p.height,p.accent);
            clipped_rect(p.x+p.width-1,p.y,1,p.height,p.accent);
        }
        if(p.tab&&p.checked&&p.width>4&&p.height>=3){
            const int thickness=std::min(3,p.height-1);
            clipped_rect(p.x+2,p.y+p.height-thickness,p.width-4,thickness,p.accent);
        }
        int text_x=p.x+std::min(8,p.width);
        if((p.checkbox||p.radio)&&p.width>=14&&p.height>=14){
            const int side=std::min({14,p.width-4,p.height-4});
            const int bx=p.x+4,by=p.y+(p.height-side)/2;
            if(p.radio){
                // Integer discs with bounded 14-pixel spans. No floating
                // point or extra raster allocation for the indicator.
                const auto disc=[&](int diameter,Color color){
                    if(diameter<=0)return;
                    const int offset=(side-diameter)/2;
                    for(int y=0;y<diameter;++y){
                        const int dy=2*y+1-diameter;int x=0;
                        while(x<diameter/2){
                            const int dx=2*x+1-diameter;
                            if(dx*dx+dy*dy<=diameter*diameter)break;
                            ++x;
                        }
                        const int length=diameter-2*x;
                        if(length>0)clipped_rect(bx+offset+x,by+offset+y,length,1,color);
                    }
                };
                disc(side,p.accent);disc(side-2,p.background);
                if(p.checked)disc(side-6,p.accent);
            }else{
                clipped_rect(bx,by,side,side,p.accent);
                if(!p.checked&&side>2)clipped_rect(bx+1,by+1,side-2,side-2,p.background);
            }
            text_x=bx+side+4;
        }
        if(p.switch_control&&p.width>=20&&p.height>=10){
            // Integer capsule and circular thumb; at most 16 rows per
            // indicator, no allocations. Position encodes the state as
            // well as color, including muted disabled controls.
            const int d=std::min({16,p.height-4,(p.width-8)/2}),track=2*d;
            const int bx=p.x+4,by=p.y+(p.height-d)/2;
            const auto mix=[](int a,int b){return static_cast<std::uint8_t>((a+b)/2);};
            const Color muted{mix(p.accent.r,p.background.r),mix(p.accent.g,p.background.g),mix(p.accent.b,p.background.b)};
            const Color off{static_cast<std::uint8_t>(p.background.r/2),static_cast<std::uint8_t>(p.background.g/2),static_cast<std::uint8_t>(p.background.b/2)};
            const Color knob=p.range_enabled?p.foreground:Color{mix(p.foreground.r,p.background.r),mix(p.foreground.g,p.background.g),mix(p.foreground.b,p.background.b)};
            const auto inset=[](int y,int diameter){
                const int dy=2*y+1-diameter;int x=0;
                while(x<diameter/2){const int dx=2*x+1-diameter;if(dx*dx+dy*dy<=diameter*diameter)break;++x;}
                return x;
            };
            for(int y=0;y<d;++y){const int x=inset(y,d);clipped_rect(bx+x,by+y,track-2*x,1,p.checked?(p.range_enabled?p.accent:muted):off);}
            const int thumb=d-4,tx=bx+(p.checked?d:0)+2;
            for(int y=0;y<thumb;++y){const int x=inset(y,thumb);clipped_rect(tx+x,by+2+y,thumb-2*x,1,knob);}
            text_x=bx+track+4;
        }
        if(p.disclosure&&p.width>=14&&p.height>=14){
            // Compact 9x9 directional triangle, clipped like all UI paint.
            // No geometry allocations; the same indicator works with any font.
            const int bx=p.x+5,by=p.y+(p.height-9)/2;
            const auto mix=[](int a,int b){return static_cast<std::uint8_t>((a+b)/2);};
            const Color color=p.range_enabled?p.accent:Color{mix(p.accent.r,p.background.r),mix(p.accent.g,p.background.g),mix(p.accent.b,p.background.b)};
            for(int i=0;i<5;++i){
                const int width=9-2*i;
                if(p.checked)clipped_rect(bx+i,by+2+i,width,1,color);
                else clipped_rect(bx+2+i,by+i,1,width,color);
            }
            text_x=bx+13;
        }
        if(p.text_align>=UiTextAlign::ParagraphLeft){
            if(p.font&&p.font!=measured_font){measured_font=p.font;measured_line_height=font::measure(p.font,"").line_height;}
            const int line_height=p.font?measured_line_height:8*scale;
            const int alignment=static_cast<int>(p.text_align)-static_cast<int>(UiTextAlign::ParagraphLeft);
            const int left=p.x+std::min(8,p.width),right=p.x+p.width-std::min(8,p.width);
            int y=p.y+std::min(4,p.height);
            // The top origin and each independent line alignment are fixed
            // in the raw widget, even for disjoint damage or scroll clips.
            const auto measure=[&](std::string_view line){return p.font?font::measure(p.font,line).width:text_size(line,scale).width;};
            const auto paint_line=[&](std::string_view line){
                if(y<cy1&&y+line_height>cy0&&right>left&&!line.empty()){
                    int x=left;
                    if(alignment){
                        const int free=std::max(0,right-left-measure(line));
                        x+=alignment==1?free/2:free;
                    }
                    if(p.font)font_text_clipped(c,p.font,x,y,line,p.foreground,std::max(left,cx0),std::max(y,cy0),std::min(right,cx1),std::min(y+line_height,cy1));
                    else text_clipped(c,x,y,line,scale,p.foreground,std::max(left,cx0),std::max(y,cy0),std::min(right,cx1),std::min(y+line_height,cy1));
                }
                y+=line_height;
            };
            detail::paragraph_lines(p.text,[&](std::string_view line){
                if(y>=cy1)return;
                if(p.range_value)detail::wrap_paragraph_line(line,std::max(0,right-left),measure,paint_line);
                else paint_line(line);
            });
            continue;
        }
        // Keep the default path identical and avoid measuring left-aligned
        // text. Align relative to the raw widget (not its scissor), so a
        // scroll or damage rectangle never changes the text's position.
        if(p.text_align!=UiTextAlign::Left&&!p.text.empty()){
            const int text_width=p.font?font::measure(p.font,p.text).width:text_size(p.text,scale).width;
            const int available=std::max(0,p.x+p.width-std::min(8,p.width)-text_x);
            const int extra=std::max(0,available-text_width);
            text_x+=p.text_align==UiTextAlign::Center?extra/2:extra;
        }
        if(p.font&&p.font!=measured_font){measured_font=p.font;measured_line_height=font::measure(p.font,"").line_height;}
        const int line_height=p.font?measured_line_height:8*scale;
        const int ty=p.y+std::max(0,(p.height-line_height)/2);
        if(p.range_kind==UiRangeKind::SpinBox){
            const int side=ui_spin_button_width(p.width,p.height);
            const auto mix=[](int a,int b){return static_cast<std::uint8_t>((a+b)/2);};
            const Color muted{mix(p.foreground.r,p.background.r),mix(p.foreground.g,p.background.g),mix(p.foreground.b,p.background.b)};
            const Color groove{static_cast<std::uint8_t>(p.background.r/2),static_cast<std::uint8_t>(p.background.g/2),static_cast<std::uint8_t>(p.background.b/2)};
            if(side){
                const int sy=p.y+1,sh=p.height-2,r=p.x+p.width-side;
                clipped_rect(p.x+1,sy,side-1,sh,groove);clipped_rect(r,sy,side-1,sh,groove);
                const int cy=p.y+p.height/2,half=std::min({3,(side-2)/2,(p.height-2)/2});
                const int lx=p.x+side/2,rx=r+side/2;
                const Color minus=p.range_enabled&&p.range_value>0?p.foreground:muted;
                const Color plus=p.range_enabled&&p.range_value<ui_range_max?p.foreground:muted;
                clipped_rect(lx-half,cy,2*half+1,1,minus);
                clipped_rect(rx-half,cy,2*half+1,1,plus);
                clipped_rect(rx,cy-half,1,2*half+1,plus);
            }
            // Number formatting stays on a small stack buffer. A label fits
            // above the number only in a sufficiently tall widget.
            std::array<char,8> digits{};const auto converted=std::to_chars(digits.data(),digits.data()+digits.size(),p.range_value);
            const std::string_view value(digits.data(),static_cast<std::size_t>(converted.ptr-digits.data()));
            const int left=p.x+side+2,right=p.x+p.width-side-2;
            if(right>left){
                const bool show_label=!p.text.empty()&&p.height>=2*line_height+4;
                const int value_y=show_label?p.y+p.height-line_height-2:ty;
                const int number_width=p.font?font::measure(p.font,value).width:text_size(value,scale).width;
                const int value_x=left+std::max(0,(right-left-number_width)/2);
                const auto draw=[&](std::string_view str,int x,int y,int bottom){
                    if(p.font)font_text_clipped(c,p.font,x,y,str,p.range_enabled?p.foreground:muted,std::max(left,cx0),cy0,std::min(right,cx1),std::min(bottom,cy1));
                    else text_clipped(c,x,y,str,scale,p.range_enabled?p.foreground:muted,std::max(left,cx0),cy0,std::min(right,cx1),std::min(bottom,cy1));
                };
                if(show_label){
                    const int label_width=p.font?font::measure(p.font,p.text).width:text_size(p.text,scale).width;
                    const int free=std::max(0,right-left-label_width);
                    const int label_x=left+(p.text_align==UiTextAlign::Left?0:p.text_align==UiTextAlign::Center?free/2:free);
                    draw(p.text,label_x,p.y+1,value_y);
                }
                draw(value,value_x,value_y,p.y+p.height);
            }
            continue;
        }
        if(p.range_kind!=UiRangeKind::None){
            const auto track=ui_range_track(p.x,p.width);
            const bool slider=p.range_kind==UiRangeKind::Slider;
            const int track_height=std::min(p.height,slider?6:8);
            const bool show_label=!p.text.empty()&&p.height>=line_height+track_height+4;
            const int track_y=show_label?p.y+p.height-track_height-2:p.y+(p.height-track_height)/2;
            const int filled=static_cast<int>((static_cast<std::int64_t>(track.width)*p.range_value+ui_range_max/2)/ui_range_max);
            const Color accent=p.range_enabled?p.accent:Color{
                static_cast<std::uint8_t>((static_cast<int>(p.accent.r)+p.background.r)/2),
                static_cast<std::uint8_t>((static_cast<int>(p.accent.g)+p.background.g)/2),
                static_cast<std::uint8_t>((static_cast<int>(p.accent.b)+p.background.b)/2)};
            const Color groove{static_cast<std::uint8_t>(p.background.r/2),static_cast<std::uint8_t>(p.background.g/2),static_cast<std::uint8_t>(p.background.b/2)};
            clipped_rect(track.x,track_y,track.width,track_height,groove);
            if(filled)clipped_rect(track.x,track_y,filled,track_height,accent);
            if(slider){
                const int thumb=std::min(track.width,6),th=std::min(p.height,track_height+4);
                const int center=track.x+static_cast<int>((static_cast<std::int64_t>(track.width-1)*p.range_value+ui_range_max/2)/ui_range_max);
                const int tx=std::clamp(center-thumb/2,track.x,track.x+track.width-thumb);
                const int thumb_y=std::clamp(track_y-(th-track_height)/2,p.y,p.y+p.height-th);
                clipped_rect(tx,thumb_y,thumb,th,p.range_enabled?p.foreground:accent);
            }
            if(show_label){
                const int label_y=p.y+1;
                if(p.font)font_text_clipped(c,p.font,text_x,label_y,p.text,p.foreground,std::max(text_x,cx0),cy0,cx1,std::min(cy1,track_y));
                else text_clipped(c,text_x,label_y,p.text,scale,p.foreground,cx0,cy0,cx1,std::min(cy1,track_y));
            }
            continue;
        }
        if(p.selection_begin<p.selection_end){
            // Tint the accent dark for light text, light for dark text. This
            // keeps the same glyph color without a second clipped glyph pass.
            const bool light_text=(299*p.foreground.r+587*p.foreground.g+114*p.foreground.b)>=128000;
            const auto tint=[&](int accent){return static_cast<std::uint8_t>(light_text?accent*3/8:(accent*3+255*5)/8);};
            const Color color{tint(p.accent.r),tint(p.accent.g),tint(p.accent.b)};
            auto highlight=[&](int a,int b){
                const int left=std::max(text_x,text_x+a-p.text_scroll);
                const int right=std::min(p.x+p.width-1,text_x+b-p.text_scroll);
                const int height=std::min(line_height,p.y+p.height-1-ty);
                if(right>left&&height>0)clipped_rect(left,ty,right-left,height,color);
            };
            if(p.font){
                std::array<font::SelectionSpan,256> spans;
                const auto n=font::selection_spans(p.font,p.text,p.selection_begin,p.selection_end,spans);
                for(std::size_t i=0;i<n;++i)highlight(spans[i].begin,spans[i].end);
            }else{
                int a=0,b=0;
                for(std::size_t pos=0;pos<p.selection_end;pos+=detail::utf8_width(p.text,pos)){
                    if(pos<p.selection_begin)++a;
                    ++b;
                }
                highlight(a*6*scale,b*6*scale);
            }
        }
        if(p.font)font_text_clipped(c,p.font,text_x-p.text_scroll,ty,p.text,p.foreground,
                                  std::max(text_x,cx0),cy0,cx1,cy1);
        else text_clipped(c,text_x,ty,p.text,scale,p.foreground,cx0,cy0,cx1,cy1);
        if(p.caret>=0&&p.caret<=(p.font?4096:256)){
            const int cx=text_x+(p.font?p.caret:p.caret*6*scale);
            if(cx<p.x+p.width-1&&ty<p.y+p.height-1)
                clipped_rect(cx,ty,1,std::min(p.font?line_height:7*scale,p.y+p.height-1-ty),p.accent);
        }
    }
    }
    return c.revision;
}
}
std::optional<std::uint64_t> paint_ui(Handle id,int width,int height,Color background,int scale,std::span<const UiPaint> widgets,std::optional<UiDamage> damage,std::optional<std::uint64_t> expected,std::span<const UiDamage> clips,std::span<UiImagePaint> images,std::span<const UiRoundedPaint> rounded){
    return paint_ui_impl(id,width,height,background,scale,widgets,damage,expected,clips,images,{},rounded);
}
std::optional<std::uint64_t> paint_ui_regions(Handle id,int width,int height,Color background,int scale,std::span<const UiPaint> widgets,std::span<const UiDamage> regions,std::uint64_t expected,std::span<const UiDamage> clips,std::span<UiImagePaint> images,std::span<const UiRoundedPaint> rounded){
    if(regions.empty())throw std::runtime_error("UI region batch must not be empty.");
    return paint_ui_impl(id,width,height,background,scale,widgets,std::nullopt,expected,clips,images,regions,rounded);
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

namespace {
constexpr auto png_crc_table=[]{
    std::array<std::uint32_t,256> table{};
    for(std::uint32_t i=0;i<table.size();++i){auto c=i;for(int bit=0;bit<8;++bit)c=(c>>1)^((c&1)?0xedb88320u:0);table[i]=c;}
    return table;
}();
void png_u32(std::ostream& stream,std::uint32_t value){
    const std::array<char,4> bytes{static_cast<char>(value>>24),static_cast<char>(value>>16),static_cast<char>(value>>8),static_cast<char>(value)};
    stream.write(bytes.data(),bytes.size());
}
void png_chunk(std::ostream& stream,const char (&type)[5],std::span<const std::uint8_t> payload){
    png_u32(stream,static_cast<std::uint32_t>(payload.size()));stream.write(type,4);
    if(!payload.empty())stream.write(reinterpret_cast<const char*>(payload.data()),static_cast<std::streamsize>(payload.size()));
    std::uint32_t crc=0xffffffffu;const auto update=[&](std::uint8_t b){crc=png_crc_table[(crc^b)&255u]^(crc>>8);};
    for(int i=0;i<4;++i)update(static_cast<std::uint8_t>(type[i]));
    for(auto b:payload)update(b);
    png_u32(stream,crc^0xffffffffu);
}
}
bool save_png(Handle id,const std::string& path){
    auto& e=engine();std::lock_guard lock(e.mutex);const auto& c=e.get(id);
    std::ofstream out(path,std::ios::binary);if(!out)return false;
    const std::array<std::uint8_t,8> signature{137,80,78,71,13,10,26,10};
    out.write(reinterpret_cast<const char*>(signature.data()),signature.size());
    std::array<std::uint8_t,13> header{};
    const auto put=[&](int offset,std::uint32_t n){for(int i=0;i<4;++i)header[offset+i]=static_cast<std::uint8_t>(n>>(24-i*8));};
    put(0,c.width);put(4,c.height);header[8]=8;header[9]=6; // RGBA8 non-interlaced
    png_chunk(out,"IHDR",header);
    // Zlib header + independent stored DEFLATE scanlines in a single
    // stream, split into IDAT chunks. Bounded one-row scratch (<=16 KiB).
    // Filter byte zero leaves exact straight RGBA samples unchanged.
    const auto len=static_cast<std::uint16_t>(1+c.width*4);
    const auto inverse=static_cast<std::uint16_t>(~len);
    std::vector<std::uint8_t> row;row.reserve(len+11);
    std::uint32_t adler_a=1,adler_b=0;
    for(int y=0;y<c.height;++y){
        row.clear();if(y==0){row.push_back(0x78);row.push_back(0x01);}
        row.push_back(y==c.height-1?1:0); // BFINAL, BTYPE=00, byte aligned
        row.push_back(static_cast<std::uint8_t>(len));row.push_back(static_cast<std::uint8_t>(len>>8));
        row.push_back(static_cast<std::uint8_t>(inverse));row.push_back(static_cast<std::uint8_t>(inverse>>8));
        const auto sample=[&](std::uint8_t v){row.push_back(v);adler_a+=v;if(adler_a>=65521)adler_a-=65521;adler_b+=adler_a;if(adler_b>=65521)adler_b-=65521;};
        sample(0);
        for(int x=0;x<c.width;++x){const auto& color=c.pixels[static_cast<std::size_t>(y)*c.width+x];sample(color.r);sample(color.g);sample(color.b);sample(color.a);}
        if(y==c.height-1){const auto sum=(adler_b<<16)|adler_a;for(int i=3;i>=0;--i)row.push_back(static_cast<std::uint8_t>(sum>>(i*8)));}
        png_chunk(out,"IDAT",row);if(!out)return false;
    }
    png_chunk(out,"IEND",{});out.close();return !out.fail();
}

namespace {
class PngZlib {
#ifdef _WIN32
    HMODULE lib=nullptr;
#else
    void* lib=nullptr;
#endif
public:
    using Uncompress=int(*)(unsigned char*,unsigned long*,const unsigned char*,unsigned long*);
    Uncompress uncompress=nullptr;
    PngZlib(){
        const auto* override_path=std::getenv("RAVEN_ZLIB_LIBRARY");
#ifdef _WIN32
        const char* names[]={"zlib1.dll","zlib.dll"};
        const auto open=[](const char* name){return LoadLibraryA(name);};
#elif defined(__APPLE__)
        const char* names[]={"/usr/lib/libz.1.dylib","libz.1.dylib","libz.dylib"};
        const auto open=[](const char* name){return dlopen(name,RTLD_NOW|RTLD_LOCAL);};
#else
        const char* names[]={"libz.so.1","libz.so"};
        const auto open=[](const char* name){return dlopen(name,RTLD_NOW|RTLD_LOCAL);};
#endif
        if(override_path&&*override_path)lib=open(override_path);
        else for(auto name:names)if((lib=open(name)))break;
        if(!lib)return;
#ifdef _WIN32
        uncompress=reinterpret_cast<Uncompress>(GetProcAddress(lib,"uncompress2"));
#else
        uncompress=reinterpret_cast<Uncompress>(dlsym(lib,"uncompress2"));
#endif
    }
    ~PngZlib(){
        if(!lib)return;
#ifdef _WIN32
        FreeLibrary(lib);
#else
        dlclose(lib);
#endif
    }
    PngZlib(const PngZlib&)=delete;PngZlib& operator=(const PngZlib&)=delete;
};
std::uint32_t png_read_u32(const std::uint8_t* b){return (std::uint32_t(b[0])<<24)|(std::uint32_t(b[1])<<16)|(std::uint32_t(b[2])<<8)|b[3];}
int png_paeth(int a,int b,int c){
    int p=a+b-c,pa=std::abs(p-a),pb=std::abs(p-b),pc=std::abs(p-c);
    return pa<=pb&&pa<=pc?a:pb<=pc?b:c;
}
}
bool png_available(){PngZlib z;return z.uncompress!=nullptr;}
Handle load_png(const std::string& path){
    constexpr std::size_t max_file=80u*1024u*1024u,max_compressed=72u*1024u*1024u;
    std::ifstream in(path,std::ios::binary);if(!in)throw std::runtime_error("Cannot open PNG image.");
    std::size_t consumed=0;
    const auto read=[&](std::span<std::uint8_t> bytes){
        if(bytes.size()>max_file-consumed)throw std::runtime_error("PNG file exceeds 80 MiB.");
        if(!bytes.empty()&&!in.read(reinterpret_cast<char*>(bytes.data()),static_cast<std::streamsize>(bytes.size())))throw std::runtime_error("Truncated PNG.");
        consumed+=bytes.size();
    };
    std::array<std::uint8_t,8> signature{};read(signature);
    if(signature!=std::array<std::uint8_t,8>{137,80,78,71,13,10,26,10})throw std::runtime_error("Invalid PNG signature.");
    int w=0,h=0,kind=-1,channels=0;bool header=false,palette_seen=false,transparent_seen=false,idat=false,closed_idat=false;
    std::vector<std::uint8_t> compressed,palette,transparent;
    std::array<std::uint8_t,65536> scratch{};
    for(std::size_t count=0;;++count){
        if(count>=65536)throw std::runtime_error("PNG chunk count exceeded.");
        std::array<std::uint8_t,8> prefix{};read(prefix);const auto len=png_read_u32(prefix.data());
        if(len>max_file-consumed||max_file-consumed-len<4)throw std::runtime_error("PNG chunk exceeds file budget.");
        const auto type=std::string_view(reinterpret_cast<const char*>(prefix.data()+4),4);
        for(char x:type)if(!((x>='A'&&x<='Z')||(x>='a'&&x<='z')))throw std::runtime_error("Invalid PNG chunk type.");
        if(type[2]>='a'&&type[2]<='z')throw std::runtime_error("Invalid PNG reserved chunk bit.");
        if(!header&&type!="IHDR")throw std::runtime_error("PNG requires IHDR first.");
        if(idat&&type!="IDAT")closed_idat=true;
        std::uint32_t crc=0xffffffffu;
        const auto update=[&](std::uint8_t v){crc=png_crc_table[(crc^v)&255u]^(crc>>8);};
        for(int i=4;i<8;++i)update(prefix[i]);
        const auto body=[&](std::span<std::uint8_t> b){read(b);for(auto v:b)update(v);};
        if(type=="IDAT"){
            if(closed_idat||!header||(kind==3&&!palette_seen))throw std::runtime_error("Invalid PNG image-data order.");
            if(len>max_compressed-compressed.size())throw std::runtime_error("PNG compressed data exceeds 72 MiB.");
            const auto old=compressed.size();compressed.resize(old+len);body(std::span<std::uint8_t>(compressed).subspan(old));idat=true;
        }else if(type=="IHDR"||type=="PLTE"||type=="tRNS"||type=="IEND"){
            if(len>768)throw std::runtime_error("Invalid PNG metadata size.");
            body(std::span<std::uint8_t>(scratch).first(len));
            if(type=="IHDR"){
                if(header||len!=13)throw std::runtime_error("Invalid PNG IHDR.");
                const auto width=png_read_u32(scratch.data()),height=png_read_u32(scratch.data()+4);
                if(!width||!height||width>4096||height>4096||scratch[8]!=8||scratch[10]||scratch[11]||scratch[12])
                    throw std::runtime_error("PNG requires 1..4096 dimensions, 8-bit samples and no interlace.");
                w=static_cast<int>(width);h=static_cast<int>(height);kind=scratch[9];
                switch(kind){case 0:case 3:channels=1;break;case 2:channels=3;break;case 4:channels=2;break;case 6:channels=4;break;default:throw std::runtime_error("Unsupported PNG color type.");}
                header=true;
            }else if(type=="PLTE"){
                if(palette_seen||idat||!len||len%3||kind==0||kind==4)throw std::runtime_error("Invalid PNG palette.");
                palette.assign(scratch.begin(),scratch.begin()+len);palette_seen=true;
            }else if(type=="tRNS"){
                const bool valid=kind==0?len==2&&scratch[0]==0:kind==2?len==6&&scratch[0]==0&&scratch[2]==0&&scratch[4]==0:kind==3?palette_seen&&len>0&&len<=palette.size()/3:false;
                if(transparent_seen||idat||!valid)throw std::runtime_error("Invalid PNG transparency.");
                transparent.assign(scratch.begin(),scratch.begin()+len);transparent_seen=true;
            }else if(len||!idat||compressed.empty())throw std::runtime_error("Invalid PNG IEND.");
        }else{
            if(type[0]>='A'&&type[0]<='Z')throw std::runtime_error("Unsupported critical PNG chunk.");
            std::size_t remaining=len;while(remaining){const auto take=std::min(remaining,scratch.size());body(std::span<std::uint8_t>(scratch).first(take));remaining-=take;}
        }
        std::array<std::uint8_t,4> stored{};read(stored);
        if((crc^0xffffffffu)!=png_read_u32(stored.data()))throw std::runtime_error("PNG CRC mismatch.");
        if(type=="IEND"){if(in.peek()!=std::char_traits<char>::eof())throw std::runtime_error("PNG trailing bytes.");break;}
    }
    const std::size_t stride=static_cast<std::size_t>(w)*channels,scan=stride+1;
    std::vector<std::uint8_t> data(scan*h);
    PngZlib z;if(!z.uncompress)throw std::runtime_error("PNG decoding requires zlib with uncompress2.");
    unsigned long dest_len=static_cast<unsigned long>(data.size()),src_len=static_cast<unsigned long>(compressed.size());
    if(z.uncompress(data.data(),&dest_len,compressed.data(),&src_len)!=0||dest_len!=data.size()||src_len!=compressed.size())
        throw std::runtime_error("PNG compressed data does not match dimensions.");
    std::vector<std::uint8_t>().swap(compressed);
    for(int y=0;y<h;++y){
        auto* row=data.data()+static_cast<std::size_t>(y)*scan+1;const auto filter=row[-1];
        if(filter>4)throw std::runtime_error("Invalid PNG filter.");
        const auto* prev=y?row-scan:nullptr;
        for(std::size_t x=0;x<stride;++x){
            const int a=x>=static_cast<std::size_t>(channels)?row[x-channels]:0,b=prev?prev[x]:0,c=prev&&x>=static_cast<std::size_t>(channels)?prev[x-channels]:0;
            const int predictor=filter==0?0:filter==1?a:filter==2?b:filter==3?(a+b)/2:png_paeth(a,b,c);
            row[x]=static_cast<std::uint8_t>(row[x]+predictor);
            if(kind==3&&row[x]>=palette.size()/3)throw std::runtime_error("PNG palette index out of range.");
        }
    }
    auto& e=engine();std::lock_guard lock(e.mutex);const auto id=e.create(w,h);auto& canvas=e.get(id);
    for(int y=0;y<h;++y){const auto* row=data.data()+static_cast<std::size_t>(y)*scan+1;
        for(int x=0;x<w;++x){const auto* p=row+static_cast<std::size_t>(x)*channels;Color color{};
            if(kind==6)color={p[0],p[1],p[2],p[3]};
            else if(kind==4)color={p[0],p[0],p[0],p[1]};
            else if(kind==0)color={p[0],p[0],p[0],static_cast<std::uint8_t>(!transparent.empty()&&p[0]==transparent[1]?0:255)};
            else if(kind==2)color={p[0],p[1],p[2],static_cast<std::uint8_t>(!transparent.empty()&&p[0]==transparent[1]&&p[1]==transparent[3]&&p[2]==transparent[5]?0:255)};
            else {const auto i=static_cast<std::size_t>(p[0]);color={palette[3*i],palette[3*i+1],palette[3*i+2],static_cast<std::uint8_t>(i<transparent.size()?transparent[i]:255)};}
            canvas.pixels[static_cast<std::size_t>(y)*w+x]=color;
        }
    }
    return id;
}
Handle load_ppm(const std::string& path) {
    std::ifstream in(path,std::ios::binary);
    if(!in)throw std::runtime_error("Cannot open PPM image.");
    // Bounded header, comments and whitespace before each token; consume
    // exactly one delimiter after maxval (CRLF is accepted as one newline).
    std::size_t header=0;
    auto get=[&](){
        if(++header>65536)throw std::runtime_error("PPM header too large.");
        return in.get();
    };
    auto space=[](int ch){return ch!=EOF&&std::isspace(static_cast<unsigned char>(ch));};
    auto token=[&](){
        int ch=get();
        for(;;){
            if(space(ch)){ch=get();continue;}
            if(ch=='#'){while(ch!=EOF&&ch!='\n'&&ch!='\r')ch=get();ch=get();continue;}
            break;
        }
        std::string value;
        while(ch!=EOF&&!space(ch)){
            if(value.size()>=16)throw std::runtime_error("Invalid PPM token.");
            value.push_back(static_cast<char>(ch));ch=get();
        }
        if(value.empty()||ch==EOF)throw std::runtime_error("Truncated PPM header.");
        if(ch=='\r'&&in.peek()=='\n')get();
        return value;
    };
    auto dimension=[&](){
        const auto s=token();
        int n=0;
        for(char ch:s){
            if(ch<'0'||ch>'9'||n>4096)throw std::runtime_error("Invalid PPM dimension.");
            n=n*10+ch-'0';
        }
        if(n<1||n>4096)throw std::runtime_error("Invalid PPM dimension.");
        return n;
    };
    if(token()!="P6")throw std::runtime_error("Only binary P6 PPM is supported.");
    const int w=dimension(),h=dimension();
    if(token()!="255")throw std::runtime_error("PPM maxval must be 255.");
    auto& e=engine();std::lock_guard lock(e.mutex);
    const auto id=e.create(w,h);
    auto& c=e.get(id);
    try{
        std::vector<unsigned char> row(static_cast<std::size_t>(w)*3);
        for(int y=0;y<h;++y){
            if(!in.read(reinterpret_cast<char*>(row.data()),static_cast<std::streamsize>(row.size())))
                throw std::runtime_error("Truncated PPM pixels.");
            for(int x=0;x<w;++x){
                const auto i=static_cast<std::size_t>(x)*3;
                c.pixels[static_cast<std::size_t>(y)*w+x]={row[i],row[i+1],row[i+2],255};
            }
        }
    }catch(...){e.total_pixels-=c.pixels.size();e.canvases.erase(id);throw;}
    return id;
}
std::size_t copy_region(Handle dst,Handle src,int sx,int sy,int w,int h,int dx,int dy){
    if(w<0||h<0)throw std::runtime_error("Copy region dimensions must be nonnegative.");
    auto& e=engine();std::lock_guard lock(e.mutex);
    auto& destination=e.get(dst);const auto& source=e.get(src);
    // Parameter-space clipping keeps source and destination aligned even
    // at INT_MIN/INT_MAX coordinates and huge offscreen rectangles.
    const std::int64_t left=std::max({std::int64_t{0},-std::int64_t(sx),-std::int64_t(dx)});
    const std::int64_t top=std::max({std::int64_t{0},-std::int64_t(sy),-std::int64_t(dy)});
    const std::int64_t right=std::min({std::int64_t(w),std::int64_t(source.width)-sx,std::int64_t(destination.width)-dx});
    const std::int64_t bottom=std::min({std::int64_t(h),std::int64_t(source.height)-sy,std::int64_t(destination.height)-dy});
    if(left>=right||top>=bottom||(dst==src&&sx==dx&&sy==dy))return 0;
    const int x0=static_cast<int>(std::int64_t(sx)+left),y0=static_cast<int>(std::int64_t(sy)+top);
    const int x1=static_cast<int>(std::int64_t(dx)+left),y1=static_cast<int>(std::int64_t(dy)+top);
    const int width=static_cast<int>(right-left),height=static_cast<int>(bottom-top);
    const auto bytes=static_cast<std::size_t>(width)*sizeof(Color);
    // A downward overlapping self-copy must process bottom rows first;
    // memmove handles horizontal overlap within each row. Distinct buffers
    // have no alias, so use memcpy. No intermediate image allocation.
    const bool backwards=dst==src&&y1>y0&&y1<y0+height;
    for(int i=0;i<height;++i){
        const int row=backwards?height-1-i:i;
        const auto* from=source.pixels.data()+static_cast<std::size_t>(y0+row)*source.width+x0;
        auto* into=destination.pixels.data()+static_cast<std::size_t>(y1+row)*destination.width+x1;
        if(dst==src)std::memmove(into,from,bytes);else std::memcpy(into,from,bytes);
    }
    destination.mark_ui(UiDamage{x1,y1,width,height});
    return static_cast<std::size_t>(width)*height;
}
void blit(Handle dst,Handle src,int x,int y,std::uint8_t opacity) {
    auto& e=engine();std::lock_guard lock(e.mutex);
    auto& d=e.get_write(dst);const auto& s=e.get(src);
    if(dst==src)throw std::runtime_error("Blit requires distinct canvases.");
    const auto x0=std::max<std::int64_t>(0,x),y0=std::max<std::int64_t>(0,y);
    const auto x1=std::min<std::int64_t>(d.width,static_cast<std::int64_t>(x)+s.width);
    const auto y1=std::min<std::int64_t>(d.height,static_cast<std::int64_t>(y)+s.height);
    for(auto yy=y0;yy<y1;++yy)for(auto xx=x0;xx<x1;++xx){
        const auto& p=s.pixels[static_cast<std::size_t>(yy-y)*s.width+static_cast<std::size_t>(xx-x)];
        auto& q=d.pixels[static_cast<std::size_t>(yy)*d.width+static_cast<std::size_t>(xx)];
        const int a=(opacity*p.a+127)/255;
        auto mix=[a](int source,int dest){return static_cast<uint8_t>((source*a+dest*(255-a)+127)/255);};
        q={mix(p.r,q.r),mix(p.g,q.g),mix(p.b,q.b),255};
    }
}

namespace {
struct SpriteClip {int x0,y0,x1,y1;};
SpriteClip sprite_clip(const Canvas& d,const Sprite& s){
    return {static_cast<int>(std::clamp<std::int64_t>(s.x,0,d.width)),
            static_cast<int>(std::clamp<std::int64_t>(s.y,0,d.height)),
            static_cast<int>(std::clamp<std::int64_t>(static_cast<std::int64_t>(s.x)+s.width,0,d.width)),
            static_cast<int>(std::clamp<std::int64_t>(static_cast<std::int64_t>(s.y)+s.height,0,d.height))};
}
inline void sprite_over(const Color& source,Color& dest,int opacity){
    const int sa=(opacity*source.a+127)/255;
    if(!sa)return;
    if(sa==255){dest=source;dest.a=255;return;}
    const int da=dest.a, inv=255-sa;
    if(da==255){
        const auto mix=[&](int s,int d){return static_cast<std::uint8_t>((s*sa+d*inv+127)/255);};
        dest={mix(source.r,dest.r),mix(source.g,dest.g),mix(source.b,dest.b),255};return;
    }
    // Straight-alpha source-over; retain alpha for intermediate canvases.
    // Denominator is nonzero because sa>0, and all products fit int32.
    const int a=sa*255+da*inv;
    const auto mix=[&](int s,int d){return static_cast<std::uint8_t>((s*sa*255+d*da*inv+a/2)/a);};
    dest={mix(source.r,dest.r),mix(source.g,dest.g),mix(source.b,dest.b),static_cast<std::uint8_t>((a+127)/255)};
}
}
namespace {
void validate_sprite(const Canvas& source,const Sprite& s){
    if(s.sx<0||s.sy<0||s.sw<1||s.sh<1||s.sx>source.width||s.sy>source.height||
       s.sw>source.width-s.sx||s.sh>source.height-s.sy||
       s.width<1||s.height<1||s.width>4096||s.height>4096)
        throw std::runtime_error("Invalid sprite source or destination rectangle.");
}
void include_sprite_damage(const Sprite& s,SpriteClip clip,std::uint64_t& pixels,std::optional<UiDamage>& damage){
    if(!s.opacity||clip.x0>=clip.x1||clip.y0>=clip.y1)return;
    pixels+=static_cast<std::uint64_t>(clip.x1-clip.x0)*(clip.y1-clip.y0);
    if(pixels>max_sprite_batch_pixels)throw std::runtime_error("Sprite batch pixel budget exceeded.");
    if(!damage)damage=UiDamage{clip.x0,clip.y0,clip.x1-clip.x0,clip.y1-clip.y0};
    else{
        const int x=std::min(damage->x,clip.x0),y=std::min(damage->y,clip.y0);
        const int right=std::max(damage->x+damage->width,clip.x1),bottom=std::max(damage->y+damage->height,clip.y1);
        damage=UiDamage{x,y,right-x,bottom-y};
    }
}
void raster_sprite(Canvas& d,const Canvas& source,const Sprite& s,SpriteClip clip){
    if(!s.opacity||clip.x0>=clip.x1||clip.y0>=clip.y1)return;
        const int xstep=s.sw/s.width,xremainder=s.sw%s.width;
        const auto xoffset=(static_cast<std::int64_t>(clip.x0)-s.x)*s.sw;
        const int initial_x=static_cast<int>(xoffset/s.width),initial_error=static_cast<int>(xoffset%s.width);
        for(int y=clip.y0;y<clip.y1;++y){
            const auto iy=static_cast<int>((static_cast<std::int64_t>(y)-s.y)*s.sh/s.height);
            const int sy=s.sy+(s.flip_y?s.sh-1-iy:iy);
            const auto* row=source.pixels.data()+static_cast<std::size_t>(sy)*source.width+s.sx;
            auto* out=d.pixels.data()+static_cast<std::size_t>(y)*d.width+clip.x0;
            int ix=initial_x,error=initial_error;
            // Incremental exact integer nearest sampling; no per-pixel division.
            for(int x=clip.x0;x<clip.x1;++x){
                sprite_over(row[s.flip_x?s.sw-1-ix:ix],*out++,s.opacity);
                ix+=xstep;error+=xremainder;
                if(error>=s.width){++ix;error-=s.width;}
            }
        }
}
void blend_filtered_sprite(FilteredSample sample,std::uint8_t opacity,Color& dst){
    const auto alpha=sample.a*opacity;
    if(!alpha)return;
    if(dst.a==255){blend_filtered_opaque(sample,opacity,dst);return;}
    const auto remain=filter_den-alpha;
    // Straight-alpha result from filtered premultiplied source-over.
    // Even the maximum channel numerator plus rounding fits uint64.
    static_assert(filter_den<=std::numeric_limits<std::uint64_t>::max()/(255*255+128));
    const auto dest_alpha=static_cast<std::uint64_t>(dst.a)*remain;
    const auto out_alpha=alpha*255+dest_alpha;
    const auto rounded_alpha=static_cast<std::uint8_t>((out_alpha+filter_den/2)/filter_den);
    if(!rounded_alpha)return; // no representable coverage; preserve destination
    const auto mix=[&](std::uint64_t premul,std::uint8_t old){
        return static_cast<std::uint8_t>((premul*opacity*255+dest_alpha*old+out_alpha/2)/out_alpha);
    };
    dst={mix(sample.r,dst.r),mix(sample.g,dst.g),mix(sample.b,dst.b),rounded_alpha};
}
void raster_sprite_smooth(Canvas& d,const Canvas& source,const Sprite& s,SpriteClip clip){
    if(!s.opacity||clip.x0>=clip.x1||clip.y0>=clip.y1)return;
    // Exact one-to-one sprites use the existing sampler and alpha rules.
    if(s.sw==s.width&&s.sh==s.height){raster_sprite(d,source,s,clip);return;}
    const UiImageRegion region{s.sx,s.sy,s.sw,s.sh};
    for(int y=clip.y0;y<clip.y1;++y){
        const int dy=y-s.y;
        const auto sy=ui_filter_axis(s.flip_y?s.height-1-dy:dy,s.height,s.sh);
        auto* out=d.pixels.data()+static_cast<std::size_t>(y)*d.width+clip.x0;
        for(int x=clip.x0;x<clip.x1;++x){
            const int dx=x-s.x;
            const auto sx=ui_filter_axis(s.flip_x?s.width-1-dx:dx,s.width,s.sw);
            blend_filtered_sprite(sample_filtered_image(source,region,sx,sy),s.opacity,*out++);
        }
    }
}
}
namespace {
template<class Inset>
void raster_aa_shape(Canvas& c,int x,int y,int w,int h,Color color,Inset inset,std::optional<UiDamage> clip={},bool mark_damage=true){
    const auto right=static_cast<std::int64_t>(x)+w,bottom=static_cast<std::int64_t>(y)+h;
    const auto bounds=clip.value_or(UiDamage{0,0,c.width,c.height});
    const int top=std::max(y,bounds.y),end_y=static_cast<int>(std::min<std::int64_t>(bounds.y+bounds.height,bottom));
    if(!color.a||top>=end_y||right<=bounds.x||x>=bounds.x+bounds.width)return;
    const int sw=4*w;
    int min_x=c.width,max_x=0,min_y=c.height,max_y=0;
    for(int yy=top;yy<end_y;++yy){
        // Four exact subpixel scanline intervals, symmetric across X.
        // Their intersection identifies full-coverage interior pixels;
        // only boundary pixels need sample coverage calculation.
        std::array<int,4> lefts{};int outer=sw/2,inner=0;
        for(int sub=0;sub<4;++sub){
            const int lo=inset(4*(yy-y)+sub);
            lefts[static_cast<std::size_t>(sub)]=lo;outer=std::min(outer,lo);inner=std::max(inner,lo);
        }
        if(2*outer>=sw)continue;
        const int first=static_cast<int>(std::max<std::int64_t>(outer/4,static_cast<std::int64_t>(bounds.x)-x));
        const int last=static_cast<int>(std::min<std::int64_t>((sw-outer+3)/4,static_cast<std::int64_t>(bounds.x)+bounds.width-x));
        if(first>=last)continue;
        const int middle_first=std::clamp((inner+3)/4,first,last);
        const int middle_last=std::max(middle_first,std::clamp((sw-inner)/4,first,last));
        auto* row=c.pixels.data()+static_cast<std::size_t>(yy)*c.width;
        int row_first=c.width,row_last=0;
        const auto mark=[&](int a,int b){row_first=std::min(row_first,x+a);row_last=std::max(row_last,x+b);};
        const auto edge=[&](int a,int b){
            for(int xx=a;xx<b;++xx){
                int coverage=0;
                for(const int left:lefts)coverage+=std::max(0,std::min(4*(xx+1),sw-left)-std::max(4*xx,left));
                auto source=color;source.a=static_cast<std::uint8_t>((static_cast<int>(color.a)*coverage+8)/16);
                if(source.a){sprite_over(source,row[x+xx],255);mark(xx,xx+1);}
            }
        };
        edge(first,middle_first);
        if(middle_first<middle_last){
            if(color.a==255)std::fill(row+(x+middle_first),row+(x+middle_last),color);
            else for(int xx=middle_first;xx<middle_last;++xx)sprite_over(color,row[x+xx],255);
            mark(middle_first,middle_last);
        }
        edge(middle_last,last);
        if(row_first<row_last){min_x=std::min(min_x,row_first);max_x=std::max(max_x,row_last);min_y=std::min(min_y,yy);max_y=std::max(max_y,yy+1);}
    }
    if(mark_damage&&min_x<max_x)c.mark_ui(UiDamage{min_x,min_y,max_x-min_x,max_y-min_y});
}
void raster_rounded_ui(Canvas& c,int x,int y,int w,int h,int radius,Color color,int cx0,int cy0,int cx1,int cy1){
    const int sh=4*h,sr=4*radius;
    const auto limit=static_cast<std::int64_t>(2*sr)*(2*sr);
    raster_aa_shape(c,x,y,w,h,color,[=](int q){
        const int mirror=std::min(q,sh-1-q);if(mirror>=sr)return 0;
        const auto dy=static_cast<std::int64_t>(2*sr-(2*mirror+1));
        const auto remaining=limit-dy*dy;int lo=0,hi=sr;
        while(lo<hi){const int mid=lo+(hi-lo)/2;const auto dx=static_cast<std::int64_t>(2*sr-(2*mid+1));if(dx*dx<=remaining)hi=mid;else lo=mid+1;}
        return lo;
    },UiDamage{cx0,cy0,cx1-cx0,cy1-cy0},false);
}
}
void ellipse_aa(Handle id,int x,int y,int w,int h,Color color){
    if(w<1||h<1||w>4096||h>4096)throw std::runtime_error("Ellipse dimensions must be 1..4096.");
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    const int sw=4*w,sh=4*h;
    const auto ww=static_cast<std::int64_t>(w)*w,hh=static_cast<std::int64_t>(h)*h,limit=16*ww*hh;
    raster_aa_shape(c,x,y,w,h,color,[=](int q){
        const auto dy=static_cast<std::int64_t>(2*q+1-sh);
        const auto remaining=limit-dy*dy*ww;
        int lo=0,hi=sw/2;
        while(lo<hi){
            const int mid=lo+(hi-lo)/2;const auto dx=static_cast<std::int64_t>(sw-(2*mid+1));
            if(dx*dx*hh<=remaining)hi=mid;else lo=mid+1;
        }
        return lo;
    });
}
void rounded_rectangle_aa(Handle id,int x,int y,int w,int h,int radius,Color color){
    if(w<1||h<1||w>4096||h>4096||radius<0||radius>4096)
        throw std::runtime_error("Rounded rectangle dimensions or radius outside bounds.");
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    const int sh=4*h,sr=4*std::min({radius,w/2,h/2});
    const auto limit=static_cast<std::int64_t>(2*sr)*(2*sr);
    raster_aa_shape(c,x,y,w,h,color,[=](int q){
        const int mirror=std::min(q,sh-1-q);
        if(mirror>=sr)return 0;
        const auto dy=static_cast<std::int64_t>(2*sr-(2*mirror+1));
        const auto remaining=limit-dy*dy;int lo=0,hi=sr;
        while(lo<hi){
            const int mid=lo+(hi-lo)/2;const auto dx=static_cast<std::int64_t>(2*sr-(2*mid+1));
            if(dx*dx<=remaining)hi=mid;else lo=mid+1;
        }
        return lo;
    });
}
namespace {
int ellipse_inset(int w,int h,int q){
    const int sw=4*w,sh=4*h;
    const auto ww=static_cast<std::int64_t>(w)*w,hh=static_cast<std::int64_t>(h)*h;
    const auto dy=static_cast<std::int64_t>(2*q+1-sh);
    const auto remaining=16*ww*hh-dy*dy*ww;
    int lo=0,hi=sw/2;
    while(lo<hi){const int mid=lo+(hi-lo)/2;const auto dx=static_cast<std::int64_t>(sw-(2*mid+1));if(dx*dx*hh<=remaining)hi=mid;else lo=mid+1;}
    return lo;
}
int rounded_inset(int h,int r,int q){
    const int sr=4*r,mirror=std::min(q,4*h-1-q);
    if(mirror>=sr)return 0;
    const auto dy=static_cast<std::int64_t>(2*sr-(2*mirror+1));
    const auto remaining=static_cast<std::int64_t>(2*sr)*(2*sr)-dy*dy;
    int lo=0,hi=sr;
    while(lo<hi){const int mid=lo+(hi-lo)/2;const auto dx=static_cast<std::int64_t>(2*sr-(2*mid+1));if(dx*dx<=remaining)hi=mid;else lo=mid+1;}
    return lo;
}
template<class Inset>
void raster_aa_outline(Canvas& c,int x,int y,int w,int h,int thickness,Color color,Inset inset){
    const int iw=w-2*thickness,ih=h-2*thickness,sw=4*w;
    if(iw<=0||ih<=0){raster_aa_shape(c,x,y,w,h,color,[=](int q){return inset(w,h,q,false);});return;}
    const auto right=static_cast<std::int64_t>(x)+w,bottom=static_cast<std::int64_t>(y)+h;
    const int top=std::max(y,0),end=static_cast<int>(std::min<std::int64_t>(bottom,c.height));
    if(!color.a||top>=end||right<=0||x>=c.width)return;
    int min_x=c.width,max_x=0,min_y=c.height,max_y=0;
    for(int yy=top;yy<end;++yy){
        std::array<int,4> outer{},inner{};int ol=sw/2,il=0;
        for(int sub=0;sub<4;++sub){
            const int q=4*(yy-y)+sub;
            outer[sub]=inset(w,h,q,false);ol=std::min(ol,outer[sub]);
            const int iq=q-4*thickness;
            inner[sub]=iq>=0&&iq<4*ih?4*thickness+inset(iw,ih,iq,true):sw/2;
            il=std::max(il,inner[sub]);
        }
        if(2*ol>=sw)continue;
        const int first=static_cast<int>(std::max<std::int64_t>(ol/4,-static_cast<std::int64_t>(x)));
        const int last=static_cast<int>(std::min<std::int64_t>((sw-ol+3)/4,static_cast<std::int64_t>(c.width)-x));
        if(first>=last)continue;
        // Common interior hole at all four subrows; no per-pixel work
        // in its fully uncovered center, preserving prior framebuffer.
        const int hole_first=std::clamp((il+3)/4,first,last);
        const int hole_last=std::max(hole_first,std::clamp((sw-il)/4,first,last));
        auto* row=c.pixels.data()+static_cast<std::size_t>(yy)*c.width;
        const auto span_count=[&](int xx,int lo){return std::max(0,std::min(4*(xx+1),sw-lo)-std::max(4*xx,lo));};
        const auto paint=[&](int a,int b){
            for(int xx=a;xx<b;++xx){
                int coverage=0;
                for(int i=0;i<4;++i)coverage+=span_count(xx,outer[i])-span_count(xx,inner[i]);
                auto src=color;src.a=static_cast<std::uint8_t>((static_cast<int>(color.a)*coverage+8)/16);
                if(!src.a)continue;
                sprite_over(src,row[x+xx],255);
                min_x=std::min(min_x,x+xx);max_x=std::max(max_x,x+xx+1);
                min_y=std::min(min_y,yy);max_y=std::max(max_y,yy+1);
            }
        };
        paint(first,hole_first);paint(hole_last,last);
    }
    if(min_x<max_x)c.mark_ui(UiDamage{min_x,min_y,max_x-min_x,max_y-min_y});
}
}
void ellipse_outline_aa(Handle id,int x,int y,int w,int h,int thickness,Color color){
    if(w<1||h<1||w>4096||h>4096||thickness<1||thickness>4096)throw std::runtime_error("Ellipse outline dimensions and thickness must be 1..4096.");
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    raster_aa_outline(c,x,y,w,h,thickness,color,[](int ww,int hh,int q,bool){return ellipse_inset(ww,hh,q);});
}
void rounded_outline_aa(Handle id,int x,int y,int w,int h,int radius,int thickness,Color color){
    if(w<1||h<1||w>4096||h>4096||radius<0||radius>4096||thickness<1||thickness>4096)throw std::runtime_error("Rounded outline dimensions, radius or thickness outside bounds.");
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    const int r=std::min({radius,w/2,h/2});
    raster_aa_outline(c,x,y,w,h,thickness,color,[=](int ww,int hh,int q,bool inner){
        const auto rr=inner?std::min({std::max(0,r-thickness),ww/2,hh/2}):r;
        return rounded_inset(hh,rr,q);
    });
}
void gradient_rectangle(Handle id,int x,int y,int w,int h,Color start,Color end,bool vertical){
    if(w<1||h<1||w>4096||h>4096)throw std::runtime_error("Gradient rectangle dimensions must be 1..4096.");
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    const int x0=std::max(x,0),y0=std::max(y,0);
    const auto right=std::min<std::int64_t>(c.width,static_cast<std::int64_t>(x)+w),bottom=std::min<std::int64_t>(c.height,static_cast<std::int64_t>(y)+h);
    if(x0>=right||y0>=bottom||(!start.a&&!end.a))return;
    const int x1=static_cast<int>(right),y1=static_cast<int>(bottom),den=(vertical?h:w)-1;
    const auto sample=[&](int t){
        if(!den)return start;
        const auto mix=[&](int a,int b){return static_cast<std::uint8_t>((a*(den-t)+b*t+den/2)/den);};
        return Color{mix(start.r,end.r),mix(start.g,end.g),mix(start.b,end.b),mix(start.a,end.a)};
    };
    int min_x=c.width,max_x=0,min_y=c.height,max_y=0;
    if(vertical){
        for(int yy=y0;yy<y1;++yy){
            const auto color=sample(yy-y);if(!color.a)continue;
            auto* row=c.pixels.data()+static_cast<std::size_t>(yy)*c.width;
            if(color.a==255)std::fill(row+x0,row+x1,color);
            else for(int xx=x0;xx<x1;++xx)sprite_over(color,row[xx],255);
            min_x=x0;max_x=x1;min_y=std::min(min_y,yy);max_y=std::max(max_y,yy+1);
        }
    }else{
        // A single clipped row of gradient colors is reused for all rows;
        // bounded stack scratch, independent of canvas height.
        std::array<Color,4096> colors{};bool opaque=true;
        for(int xx=x0;xx<x1;++xx){
            const auto color=sample(xx-x);colors[static_cast<std::size_t>(xx-x0)]=color;
            if(color.a){min_x=std::min(min_x,xx);max_x=std::max(max_x,xx+1);}
            if(color.a!=255)opaque=false;
        }
        if(min_x<max_x){
            min_y=y0;max_y=y1;
            for(int yy=y0;yy<y1;++yy){
                auto* row=c.pixels.data()+static_cast<std::size_t>(yy)*c.width;
                if(opaque)std::copy_n(colors.data(),x1-x0,row+x0);
                else for(int xx=min_x;xx<max_x;++xx)sprite_over(colors[static_cast<std::size_t>(xx-x0)],row[xx],255);
            }
        }
    }
    if(min_x<max_x)c.mark_ui(UiDamage{min_x,min_y,max_x-min_x,max_y-min_y});
}
void gradient_radial(Handle id,int x,int y,int w,int h,Color start,Color end){
    if(w<1||h<1||w>4096||h>4096)throw std::runtime_error("Radial gradient dimensions must be 1..4096.");
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    const int x0=std::max(x,0),y0=std::max(y,0);
    const auto right=std::min<std::int64_t>(c.width,static_cast<std::int64_t>(x)+w),bottom=std::min<std::int64_t>(c.height,static_cast<std::int64_t>(y)+h);
    if(x0>=right||y0>=bottom||(!start.a&&!end.a))return;
    const int x1=static_cast<int>(right),y1=static_cast<int>(bottom);
    const auto ww=static_cast<std::uint64_t>(w)*w,hh=static_cast<std::uint64_t>(h)*h,den=ww*hh;
    std::array<Color,256> colors;
    for(int i=0;i<256;++i){
        const auto mix=[&](int a,int b){return static_cast<std::uint8_t>((a*(255-i)+b*i+127)/255);};
        colors[static_cast<std::size_t>(i)]={mix(start.r,end.r),mix(start.g,end.g),mix(start.b,end.b),mix(start.a,end.a)};
    }
    // Precompute clipped horizontal squared terms; denominator and
    // numerator fit uint64, and numerator*255^2 fits for inside pixels
    // even at the 4096x4096 canvas limit.
    std::array<std::uint64_t,4096> xs;
    for(int xx=x0;xx<x1;++xx){const auto dx=static_cast<std::int64_t>(2*(xx-x)+1-w);xs[xx-x0]=static_cast<std::uint64_t>(dx*dx)*hh;}
    int min_x=c.width,max_x=0,min_y=c.height,max_y=0;
    for(int yy=y0;yy<y1;++yy){
        const auto dy=static_cast<std::int64_t>(2*(yy-y)+1-h);
        const auto y_term=static_cast<std::uint64_t>(dy*dy)*ww;
        auto* row=c.pixels.data()+static_cast<std::size_t>(yy)*c.width;
        for(int xx=x0;xx<x1;++xx){
            const auto num=xs[xx-x0]+y_term;if(num>den)continue;
            const auto scaled=num*65025u,q=scaled/den,rem=scaled%den;
            auto k=static_cast<unsigned>(std::sqrt(static_cast<double>(q)));
            // Correct integer sqrt and round to nearest radial step
            // without floating-point threshold decisions. Ties round up.
            while((k+1u)*(k+1u)<=q)++k;
            while(k*k>q)--k;
            const auto threshold=k*k+k;
            if(q>threshold||(q==threshold&&rem>=(den+3)/4))++k;
            const auto color=colors[k];if(!color.a)continue;
            sprite_over(color,row[xx],255);
            min_x=std::min(min_x,xx);max_x=std::max(max_x,xx+1);min_y=std::min(min_y,yy);max_y=std::max(max_y,yy+1);
        }
    }
    if(min_x<max_x)c.mark_ui(UiDamage{min_x,min_y,max_x-min_x,max_y-min_y});
}
void fill_polygon(Handle id,std::span<const PolygonPoint> points,Color color){
    if(points.size()<3||points.size()>max_polygon_points)
        throw std::runtime_error("Polygon requires 3..1024 points.");
    int top=max_polygon_coordinate,bottom=-max_polygon_coordinate;
    for(auto p:points){
        if(p.x < -max_polygon_coordinate||p.x > max_polygon_coordinate||
           p.y < -max_polygon_coordinate||p.y > max_polygon_coordinate)
            throw std::runtime_error("Polygon coordinate out of range.");
        top=std::min(top,p.y);bottom=std::max(bottom,p.y);
    }
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    top=std::max(top,0);bottom=std::min(bottom,c.height);
    if(!color.a||top>=bottom)return;
    std::array<int,max_polygon_points> crossings;
    int min_x=c.width,max_x=0,min_y=c.height,max_y=0;
    for(int y=top;y<bottom;++y){
        std::size_t count=0;
        auto a=points.back();
        for(auto b:points){
            auto lo=a,hi=b;a=b;
            if(lo.y>hi.y)std::swap(lo,hi);
            if(y<lo.y||y>=hi.y)continue;
            // ceil(intersection - 1/2) gives the first pixel center
            // on or to the right of this exact rational intersection.
            const std::int64_t dy=static_cast<std::int64_t>(hi.y)-lo.y,
                               dx=static_cast<std::int64_t>(hi.x)-lo.x;
            const std::int64_t numerator=2*static_cast<std::int64_t>(lo.x)*dy+
                (2*static_cast<std::int64_t>(y)+1-2*static_cast<std::int64_t>(lo.y))*dx-dy;
            const std::int64_t denominator=2*dy;
            const auto first=numerator/denominator+(numerator%denominator>0?1:0);
            crossings[count++]=static_cast<int>(first);
        }
        std::sort(crossings.begin(),crossings.begin()+count);
        auto* row=c.pixels.data()+static_cast<std::size_t>(y)*c.width;
        for(std::size_t i=1;i<count;i+=2){
            const int left=std::max(0,crossings[i-1]),right=std::min(c.width,crossings[i]);
            if(left>=right)continue;
            if(color.a==255)std::fill(row+left,row+right,color);
            else for(int x=left;x<right;++x)sprite_over(color,row[x],255);
            min_x=std::min(min_x,left);max_x=std::max(max_x,right);
            min_y=std::min(min_y,y);max_y=std::max(max_y,y+1);
        }
    }
    if(min_x<max_x)c.mark_ui(UiDamage{min_x,min_y,max_x-min_x,max_y-min_y});
}
void fill_polygon_aa(Handle id,std::span<const PolygonPoint> points,Color color){
    if(points.size()<3||points.size()>max_polygon_points)
        throw std::runtime_error("Polygon requires 3..1024 points.");
    int top=max_polygon_coordinate,bottom=-max_polygon_coordinate,left=top,right=bottom;
    for(auto p:points){
        if(p.x < -max_polygon_coordinate||p.x > max_polygon_coordinate||
           p.y < -max_polygon_coordinate||p.y > max_polygon_coordinate)
            throw std::runtime_error("Polygon coordinate out of range.");
        left=std::min(left,p.x);right=std::max(right,p.x);
        top=std::min(top,p.y);bottom=std::max(bottom,p.y);
    }
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    top=std::max(top,0);bottom=std::min(bottom,c.height);
    left=std::max(left,0);right=std::min(right,c.width);
    if(!color.a||top>=bottom||left>=right)return;
    std::array<int,max_polygon_points> crossings;
    std::array<std::uint8_t,4096> edges;
    std::array<std::int16_t,4097> differences;
    int min_x=c.width,max_x=0,min_y=c.height,max_y=0;
    for(int y=top;y<bottom;++y){
        std::fill(edges.begin()+left,edges.begin()+right,0);
        std::fill(differences.begin()+left,differences.begin()+right+1,0);
        for(int sub=0;sub<4;++sub){
            const int sample_y=4*y+sub;std::size_t count=0;
            auto a=points.back();
            for(auto b:points){
                auto lo=a,hi=b;a=b;
                if(lo.y>hi.y)std::swap(lo,hi);
                if(sample_y<4*lo.y||sample_y>=4*hi.y)continue;
                const std::int64_t dy=static_cast<std::int64_t>(hi.y)-lo.y,
                                   dx=static_cast<std::int64_t>(hi.x)-lo.x;
                const std::int64_t numerator=8*static_cast<std::int64_t>(lo.x)*dy+
                    (2*static_cast<std::int64_t>(sample_y)+1-8*static_cast<std::int64_t>(lo.y))*dx-dy;
                const std::int64_t denominator=2*dy;
                crossings[count++]=static_cast<int>(numerator/denominator+(numerator%denominator>0?1:0));
            }
            std::sort(crossings.begin(),crossings.begin()+count);
            for(std::size_t i=1;i<count;i+=2){
                const int lo=std::max(4*left,crossings[i-1]),hi=std::min(4*right,crossings[i]);
                if(lo>=hi)continue;
                const int first=lo/4,last=(hi-1)/4;
                if(first==last){edges[first]=static_cast<std::uint8_t>(edges[first]+hi-lo);continue;}
                edges[first]=static_cast<std::uint8_t>(edges[first]+4-lo%4);
                edges[last]=static_cast<std::uint8_t>(edges[last]+hi-4*last);
                // Interior full groups in O(1); resolve all spans in
                // one per-pixel prefix scan after the four subrows.
                differences[first+1]+=4;differences[last]-=4;
            }
        }
        int interior=0;auto* row=c.pixels.data()+static_cast<std::size_t>(y)*c.width;
        for(int x=left;x<right;++x){
            interior+=differences[x];const int coverage=interior+edges[x];
            auto src=color;src.a=static_cast<std::uint8_t>((static_cast<int>(color.a)*coverage+8)/16);
            if(!src.a)continue;
            sprite_over(src,row[x],255);
            min_x=std::min(min_x,x);max_x=std::max(max_x,x+1);
            min_y=std::min(min_y,y);max_y=std::max(max_y,y+1);
        }
    }
    if(min_x<max_x)c.mark_ui(UiDamage{min_x,min_y,max_x-min_x,max_y-min_y});
}
namespace {
template<bool Smooth>
void blit_sprites_checked(Handle dst,Handle src,std::span<const Sprite> sprites){
    if(sprites.size()>max_sprite_commands)throw std::runtime_error("Sprite batch capacity exceeded.");
    auto& e=engine();std::lock_guard lock(e.mutex);
    auto& d=e.get(dst);const auto& source=e.get(src);
    if(dst==src)throw std::runtime_error("Sprite batch requires distinct canvases.");
    std::uint64_t pixels=0;std::optional<UiDamage> damage;
    for(const auto& s:sprites){
        validate_sprite(source,s);include_sprite_damage(s,sprite_clip(d,s),pixels,damage);
    }
    if(!damage)return;
    d.mark_ui(damage);
    for(const auto& s:sprites){
        if constexpr(Smooth)raster_sprite_smooth(d,source,s,sprite_clip(d,s));
        else raster_sprite(d,source,s,sprite_clip(d,s));
    }
}
}
void blit_sprites(Handle dst,Handle src,std::span<const Sprite> sprites){blit_sprites_checked<false>(dst,src,sprites);}
void blit_sprites_smooth(Handle dst,Handle src,std::span<const Sprite> sprites){blit_sprites_checked<true>(dst,src,sprites);}
void blit_sprite_layers(Handle dst,std::span<const SourcedSprite> sprites){
    if(sprites.size()>max_sprite_commands)throw std::runtime_error("Sprite layer batch capacity exceeded.");
    auto& e=engine();std::lock_guard lock(e.mutex);
    auto& d=e.get(dst);const Canvas* source=nullptr;Handle last=0;
    // Canvas references stay stable under the engine lock. Cache consecutive
    // sources without sorting: opacity requires exact command order.
    auto lookup=[&](Handle id)->const Canvas&{
        if(!source||id!=last){
            if(id==dst)throw std::runtime_error("Sprite layer batch requires distinct canvases.");
            source=&e.get(id);last=id;
        }
        return *source;
    };
    std::uint64_t pixels=0;std::optional<UiDamage> damage;
    for(const auto& item:sprites){
        validate_sprite(lookup(item.source),item.sprite);
        include_sprite_damage(item.sprite,sprite_clip(d,item.sprite),pixels,damage);
    }
    if(!damage)return;
    d.mark_ui(damage);
    source=nullptr;
    for(const auto& item:sprites){
        const auto& atlas=lookup(item.source);
        const auto clip=sprite_clip(d,item.sprite);
        if(item.smooth)raster_sprite_smooth(d,atlas,item.sprite,clip);
        else raster_sprite(d,atlas,item.sprite,clip);
    }
}
Handle create_tilemap(Handle atlas,int tw,int th,int columns,int rows,std::span<const std::int32_t> tiles){
    if(tw<1||th<1||tw>4096||th>4096||columns<1||rows<1||columns>4096||rows>4096||
       static_cast<std::uint64_t>(columns)*rows>max_tilemap_cells||
       tiles.size()!=static_cast<std::size_t>(columns)*rows)
        throw std::runtime_error("Invalid tile map dimensions or cell count.");
    auto& e=engine();std::lock_guard lock(e.mutex);const auto& source=e.get(atlas);
    const int ac=source.width/tw,ar=source.height/th;
    if(!ac||!ar)throw std::runtime_error("Tile atlas requires at least one complete tile.");
    const auto limit=static_cast<std::uint32_t>(ac*ar);
    for(const auto value:tiles)if(value< -1||(value>=0&&static_cast<std::uint32_t>(value)>=limit))
        throw std::runtime_error("Tile index is outside the atlas.");
    const auto bytes=tiles.size()*sizeof(std::uint32_t);
    if(e.tilemaps.size()>=max_tilemaps||bytes>max_tilemap_total_bytes-e.tilemap_bytes)
        throw std::runtime_error("Retained tile map capacity exceeded.");
    if(!e.next||e.next>static_cast<Handle>(std::numeric_limits<int>::max()))
        throw std::runtime_error("Graphics handle space exhausted.");
    RetainedTileMap map{atlas,source.width,source.height,tw,th,ac,ar,columns,rows,{}};
    map.tiles.reserve(tiles.size());
    for(auto tile:tiles)map.tiles.push_back(static_cast<std::uint32_t>(tile));
    const auto capacity=map.tiles.capacity()*sizeof(std::uint32_t);
    if(capacity>max_tilemap_total_bytes-e.tilemap_bytes)throw std::runtime_error("Retained tile map capacity exceeded.");
    const auto id=e.next;e.tilemaps.emplace(id,std::move(map));++e.next;e.tilemap_bytes+=capacity;return id;
}
std::size_t update_tilemap(Handle id,std::span<const TileUpdate> updates){
    if(updates.size()>max_tilemap_updates)throw std::runtime_error("Tile update batch capacity exceeded.");
    auto& e=engine();std::lock_guard lock(e.mutex);auto& map=e.get_tilemap(id);
    const auto limit=map.atlas_cols*map.atlas_rows;
    for(auto u:updates){
        if(u.column<0||u.row<0||u.column>=map.columns||u.row>=map.rows||u.tile< -1||u.tile>=limit)
            throw std::runtime_error("Invalid tile update.");
    }
    std::size_t changed=0;
    for(auto u:updates){
        auto& target=map.tiles[static_cast<std::size_t>(u.row)*map.columns+u.column];
        const auto value=static_cast<std::uint32_t>(u.tile);
        if(target!=value){target=value;++changed;}
    }
    return changed;
}
std::int32_t tilemap_at(Handle id,int column,int row){
    auto& e=engine();std::lock_guard lock(e.mutex);const auto& map=e.get_tilemap(id);
    if(column<0||row<0||column>=map.columns||row>=map.rows)throw std::runtime_error("Tile coordinate is outside the map.");
    auto index=map.tiles[static_cast<std::size_t>(row)*map.columns+column];
    return index==std::numeric_limits<std::uint32_t>::max()?-1:static_cast<std::int32_t>(index);
}
namespace {
struct TileSpan {int first,end;};
TileSpan tile_span(std::int64_t start,std::int64_t end,int origin,int step,int count){
    if(end<=start)return {0,0};
    const auto lower=start-origin,upper=end-origin;
    if(upper<=0||lower>=static_cast<std::int64_t>(step)*count)return {0,0};
    // The lower bound is inclusive, upper bound exclusive. Negative
    // offsets clamp before dividing to avoid truncation-vs-floor ambiguity.
    return {static_cast<int>(std::clamp<std::int64_t>(std::max<std::int64_t>(0,lower)/step,0,count)),
            static_cast<int>(std::clamp<std::int64_t>((upper+step-1)/step,0,count))};
}
}
std::vector<TileHit> query_tilemap(Handle id,int x,int y,int width,int height,
                                 int origin_x,int origin_y,int tw,int th){
    if(width<0||height<0||tw<1||tw>4096||th<1||th>4096)
        throw std::runtime_error("Invalid tile query rectangle or cell size.");
    auto& e=engine();std::lock_guard lock(e.mutex);const auto& map=e.get_tilemap(id);
    const auto columns=tile_span(x,static_cast<std::int64_t>(x)+width,origin_x,tw,map.columns);
    const auto rows=tile_span(y,static_cast<std::int64_t>(y)+height,origin_y,th,map.rows);
    const auto count=static_cast<std::size_t>(columns.end-columns.first)*(rows.end-rows.first);
    if(count>max_tilemap_query_cells)throw std::runtime_error("Tile query covers more than 65536 cells.");
    std::vector<TileHit> result;result.reserve(std::min<std::size_t>(count,128));
    for(int row=rows.first;row<rows.end;++row)for(int col=columns.first;col<columns.end;++col){
        const auto tile=map.tiles[static_cast<std::size_t>(row)*map.columns+col];
        if(tile!=std::numeric_limits<std::uint32_t>::max())result.push_back({col,row,static_cast<std::int32_t>(tile)});
    }
    return result;
}
TileMapStats tilemap_stats(Handle id){
    auto& e=engine();std::lock_guard lock(e.mutex);const auto& map=e.get_tilemap(id);
    return {map.columns,map.rows,map.tiles.capacity()*sizeof(std::uint32_t)};
}
TileMapResourceStats tilemap_resources(){
    auto& e=engine();std::lock_guard lock(e.mutex);return {e.tilemaps.size(),e.tilemap_bytes};
}
void close_tilemap(Handle id){
    auto& e=engine();std::lock_guard lock(e.mutex);const auto& map=e.get_tilemap(id);
    e.tilemap_bytes-=map.tiles.capacity()*sizeof(std::uint32_t);e.tilemaps.erase(id);
}
std::size_t draw_tilemap(Handle dst,Handle id,int x,int y,int width,int height,std::uint8_t opacity){
    if(width<1||width>4096||height<1||height>4096)throw std::runtime_error("Invalid tile destination size.");
    auto& e=engine();std::lock_guard lock(e.mutex);const auto& map=e.get_tilemap(id);
    if(dst==map.atlas)throw std::runtime_error("Tile map requires distinct atlas and destination.");
    auto& d=e.get(dst);const auto& source=e.get(map.atlas);
    if(source.width!=map.atlas_width||source.height!=map.atlas_height)
        throw std::runtime_error("Tile atlas dimensions changed; recreate the map.");
    if(!opacity)return 0;
    // Bounds are computed in int64; only visible origins are converted to
    // int. Tile rectangles never overlap, bounding covered pixels by canvas.
    const auto columns=tile_span(0,d.width,x,width,map.columns),rows=tile_span(0,d.height,y,height,map.rows);
    const int left=columns.first,right=columns.end,top=rows.first,bottom=rows.end;
    if(left>=right||top>=bottom)return 0;
    std::uint64_t pixels=0;std::optional<UiDamage> damage;std::size_t count=0;
    for(int row=top;row<bottom;++row)for(int column=left;column<right;++column){
        const auto tile=map.tiles[static_cast<std::size_t>(row)*map.columns+column];
        if(tile==std::numeric_limits<std::uint32_t>::max())continue;
        const Sprite sprite{static_cast<int>(tile%map.atlas_cols)*map.tile_width,
            static_cast<int>(tile/map.atlas_cols)*map.tile_height,map.tile_width,map.tile_height,
            static_cast<int>(static_cast<std::int64_t>(x)+static_cast<std::int64_t>(column)*width),
            static_cast<int>(static_cast<std::int64_t>(y)+static_cast<std::int64_t>(row)*height),
            width,height,opacity};
        const auto clip=sprite_clip(d,sprite);
        if(clip.x0>=clip.x1||clip.y0>=clip.y1)continue;
        include_sprite_damage(sprite,clip,pixels,damage);
        raster_sprite(d,source,sprite,clip);++count;
    }
    if(damage)d.mark_ui(damage);
    return count;
}

namespace {
AnimationSample sample_clip(const RetainedAnimation& clip,std::uint64_t elapsed,AnimationMode mode){
    const auto total=clip.frames.back().end_ms;
    if(mode==AnimationMode::Once&&elapsed>=total){
        const auto& f=clip.frames.back();
        return {clip.frames.size()-1,f.x,f.y,f.width,f.height,0,true};
    }
    std::uint32_t pos=0;bool reverse=false;
    switch(mode){
        case AnimationMode::Loop:pos=static_cast<std::uint32_t>(elapsed%total);break;
        case AnimationMode::Once:pos=static_cast<std::uint32_t>(elapsed);break;
        case AnimationMode::PingPong:{
            const auto inner_end=clip.frames.size()>2?clip.frames[clip.frames.size()-2].end_ms:0;
            const auto interior=clip.frames.size()>2?inner_end-clip.frames.front().end_ms:0;
            const auto phase=static_cast<std::uint32_t>(elapsed%(total+interior));
            if(phase<total)pos=phase;
            else {pos=inner_end-1-(phase-total);reverse=true;}
            break;
        }
        default:throw std::runtime_error("Invalid animation playback mode.");
    }
    const auto it=std::upper_bound(clip.frames.begin(),clip.frames.end(),pos,
        [](std::uint32_t t,const CompactAnimationFrame& f){return t<f.end_ms;});
    const auto index=static_cast<std::size_t>(it-clip.frames.begin());
    const auto previous=index?clip.frames[index-1].end_ms:0;
    const auto remaining=reverse?pos-previous+1:it->end_ms-pos;
    return {index,it->x,it->y,it->width,it->height,remaining,false};
}
}
Handle create_animation(Handle atlas,std::span<const AnimationFrame> frames){
    if(frames.empty()||frames.size()>max_animation_frames)throw std::runtime_error("Animation requires 1..4096 frames.");
    auto& e=engine();std::lock_guard lock(e.mutex);const auto& source=e.get(atlas);
    if(e.animations.size()>=max_animations||frames.size()*sizeof(CompactAnimationFrame)>max_animation_bytes-e.animation_bytes)
        throw std::runtime_error("Animation capacity exceeded.");
    if(!e.next||e.next>static_cast<Handle>(std::numeric_limits<int>::max()))throw std::runtime_error("Graphics handle space exhausted.");
    RetainedAnimation clip{atlas,source.width,source.height,{}};clip.frames.reserve(frames.size());
    std::uint32_t elapsed=0;
    for(const auto& frame:frames){
        if(frame.duration_ms<1||frame.duration_ms>60000)throw std::runtime_error("Animation duration requires 1..60000 milliseconds.");
        validate_sprite(source,{frame.x,frame.y,frame.width,frame.height,0,0,1,1,255});
        elapsed+=static_cast<std::uint32_t>(frame.duration_ms);
        clip.frames.push_back({frame.x,frame.y,frame.width,frame.height,elapsed});
    }
    const auto bytes=clip.frames.capacity()*sizeof(CompactAnimationFrame);
    if(bytes>max_animation_bytes-e.animation_bytes)throw std::runtime_error("Animation capacity exceeded.");
    const auto id=e.next;e.animations.emplace(id,std::move(clip));++e.next;e.animation_bytes+=bytes;return id;
}
AnimationSample sample_animation(Handle id,std::uint64_t elapsed,AnimationMode mode){
    auto& e=engine();std::lock_guard lock(e.mutex);return sample_clip(e.get_animation(id),elapsed,mode);
}
AnimationResources animation_resources(){
    auto& e=engine();std::lock_guard lock(e.mutex);return {e.animations.size(),e.animation_bytes};
}
void close_animation(Handle id){
    auto& e=engine();std::lock_guard lock(e.mutex);e.animation_bytes-=e.get_animation(id).frames.capacity()*sizeof(CompactAnimationFrame);e.animations.erase(id);
}
std::size_t draw_animations(Handle dst,std::span<const AnimationDraw> draws){
    if(draws.size()>max_sprite_commands)throw std::runtime_error("Animation batch capacity exceeded.");
    auto& e=engine();std::lock_guard lock(e.mutex);auto& d=e.get(dst);
    const RetainedAnimation* clip=nullptr;const Canvas* source=nullptr;Handle last=0;
    const auto command=[&](const AnimationDraw& draw){
        if(!clip||last!=draw.animation){
            clip=&e.get_animation(draw.animation);last=draw.animation;
            if(dst==clip->atlas)throw std::runtime_error("Animation requires distinct atlas and destination.");
            source=&e.get(clip->atlas);
            if(source->width!=clip->atlas_width||source->height!=clip->atlas_height)
                throw std::runtime_error("Animation atlas dimensions changed; recreate the clip.");
        }
        const auto f=sample_clip(*clip,draw.elapsed_ms,draw.mode);
        return Sprite{f.x,f.y,f.width,f.height,draw.x,draw.y,draw.width,draw.height,draw.opacity,draw.flip_x,draw.flip_y};
    };
    std::uint64_t pixels=0;std::optional<UiDamage> damage;std::size_t painted=0;
    for(const auto& draw:draws){
        const auto s=command(draw);validate_sprite(*source,s);const auto bounds=sprite_clip(d,s);
        if(s.opacity&&bounds.x0<bounds.x1&&bounds.y0<bounds.y1)++painted;
        include_sprite_damage(s,bounds,pixels,damage);
    }
    if(!damage)return 0;
    d.mark_ui(damage);clip=nullptr;
    for(const auto& draw:draws){const auto s=command(draw);raster_sprite(d,*source,s,sprite_clip(d,s));}
    return painted;
}

namespace {
constexpr std::int64_t rotation_one=1ll<<24,rotation_two=2*rotation_one;
// Q24 inverse coordinate from the rectangle edge -> clamped Q16 texel centers.
UiFilterAxis rotated_filter_axis(std::int64_t pos,int dst,int src,bool flip){
    const auto extent=static_cast<std::int64_t>(dst)*rotation_two;
    if(flip)pos=extent-pos;
    const auto den=extent*2;
    const auto numerator=pos*2*src-extent;
    if(numerator<=0)return {0,0,0};
    if(numerator>=static_cast<std::int64_t>(src-1)*den)return {src-1,src-1,0};
    const auto first=static_cast<int>(numerator/den);
    const auto fraction=static_cast<std::uint64_t>(((numerator%den)*static_cast<std::int64_t>(ui_filter_one)+den/2)/den);
    return {first,first+1,fraction};
}
struct RasterRotation {std::int64_t cosine,sine,cx2,cy2;SpriteClip clip;};
std::int64_t floor_div(std::int64_t n,std::int64_t d){
    const auto q=n/d,r=n%d;return q-(r<0);
}
std::int64_t ceil_div(std::int64_t n,std::int64_t d){
    const auto q=n/d,r=n%d;return q+(r>0);
}
RasterRotation sprite_rotation(const Canvas& d,const RotatedSprite& item){
    const auto& s=item.sprite;
    const double degrees=std::remainder(item.degrees,360.0);
    std::int64_t c=0,si=0;
    bool exact=true;
    if(degrees==0)c=rotation_one;
    else if(degrees==90)si=rotation_one;
    else if(degrees==-90)si=-rotation_one;
    else if(std::abs(degrees)==180)c=-rotation_one;
    else{
        exact=false;
        const auto rad=degrees*std::numbers::pi/180.0;
        c=std::llround(std::cos(rad)*rotation_one);
        si=std::llround(std::sin(rad)*rotation_one);
    }
    // Doubled centers keep odd/even destination sizes exact at right angles.
    const auto cx2=static_cast<std::int64_t>(s.x)*2+s.width;
    const auto cy2=static_cast<std::int64_t>(s.y)*2+s.height;
    const auto ex=std::abs(c)*s.width+std::abs(si)*s.height;
    const auto ey=std::abs(si)*s.width+std::abs(c)*s.height;
    // General-angle Q24 quantization changes the inverse norm by < 1e-6;
    // a one-pixel conservative border covers the rounding difference.
    const int border=exact?0:1;
    const auto clipx=[&](auto n){return static_cast<int>(std::clamp<std::int64_t>(n,0,d.width));};
    const auto clipy=[&](auto n){return static_cast<int>(std::clamp<std::int64_t>(n,0,d.height));};
    SpriteClip clip{clipx(floor_div(cx2*rotation_one-ex,rotation_two)-border),
                    clipy(floor_div(cy2*rotation_one-ey,rotation_two)-border),
                    clipx(ceil_div(cx2*rotation_one+ex,rotation_two)+border),
                    clipy(ceil_div(cy2*rotation_one+ey,rotation_two)+border)};
    return {c,si,cx2,cy2,clip};
}
}
namespace {
void blit_rotated_sprites_locked(Canvas& d,const Canvas& source,std::span<const RotatedSprite> sprites){
    std::uint64_t pixels=0;
    // All input and candidate area budgets are checked before modifying
    // anything. No allocations or exceptions are needed in the raster loop.
    for(const auto& item:sprites){
        const auto& s=item.sprite;
        if(s.sx<0||s.sy<0||s.sw<1||s.sh<1||s.sx>source.width||s.sy>source.height||
           s.sw>source.width-s.sx||s.sh>source.height-s.sy||s.width<1||s.height<1||s.width>4096||s.height>4096||
           !std::isfinite(item.degrees)||std::abs(item.degrees)>1e9)
            throw std::runtime_error("Invalid rotated sprite rectangle or angle.");
        const auto clip=sprite_rotation(d,item).clip;
        if(!s.opacity||clip.x0>=clip.x1||clip.y0>=clip.y1)continue;
        pixels+=static_cast<std::uint64_t>(clip.x1-clip.x0)*(clip.y1-clip.y0);
        if(pixels>max_sprite_batch_pixels)throw std::runtime_error("Rotated sprite batch pixel budget exceeded.");
    }
    if(!pixels)return;
    std::optional<UiDamage> damage;
    std::array<std::uint16_t,4096> source_x,source_y;
    for(const auto& item:sprites){
        const auto& s=item.sprite;const auto turn=sprite_rotation(d,item);const auto clip=turn.clip;
        if(!s.opacity||clip.x0>=clip.x1||clip.y0>=clip.y1)continue;
        // Precompute the nearest source index for each destination lattice
        // coordinate only for enough covered pixels to amortize the table.
        const auto area=static_cast<std::int64_t>(clip.x1-clip.x0)*(clip.y1-clip.y0);
        const bool centered_cardinal=turn.sine==0||(turn.cosine==0&&s.width%2==s.height%2);
        const bool smooth=item.smooth&&!(s.sw==s.width&&s.sh==s.height&&centered_cardinal);
        const UiImageRegion region{s.sx,s.sy,s.sw,s.sh};
        const bool table=!smooth&&area>=4ll*(s.width+s.height);
        const auto ix=[&](int p){const int v=p*s.sw/s.width;return s.sx+(s.flip_x?s.sw-1-v:v);};
        const auto iy=[&](int p){const int v=p*s.sh/s.height;return s.sy+(s.flip_y?s.sh-1-v:v);};
        if(table){
            for(int i=0;i<s.width;++i)source_x[i]=static_cast<std::uint16_t>(ix(i));
            for(int i=0;i<s.height;++i)source_y[i]=static_cast<std::uint16_t>(iy(i));
        }
        const auto dx2=static_cast<std::int64_t>(clip.x0)*2+1-turn.cx2;
        const auto dy2=static_cast<std::int64_t>(clip.y0)*2+1-turn.cy2;
        auto row_u=turn.cosine*dx2+turn.sine*dy2+static_cast<std::int64_t>(s.width)*rotation_one;
        auto row_v=-turn.sine*dx2+turn.cosine*dy2+static_cast<std::int64_t>(s.height)*rotation_one;
        const auto max_u=static_cast<std::int64_t>(s.width)*rotation_two;
        const auto max_v=static_cast<std::int64_t>(s.height)*rotation_two;
        int min_x=clip.x1,min_y=clip.y1,max_x=clip.x0-1,max_y=clip.y0-1;
        for(int y=clip.y0;y<clip.y1;++y){
            auto u=row_u,v=row_v;auto* out=d.pixels.data()+static_cast<std::size_t>(y)*d.width+clip.x0;
            int first=clip.x1,last=clip.x0-1;
            for(int x=clip.x0;x<clip.x1;++x){
                if(u>=0&&v>=0&&u<max_u&&v<max_v){
                    if(smooth){
                        const auto sx=rotated_filter_axis(u,s.width,s.sw,s.flip_x);
                        const auto sy=rotated_filter_axis(v,s.height,s.sh,s.flip_y);
                        blend_filtered_sprite(sample_filtered_image(source,region,sx,sy),s.opacity,*out);
                    }else{
                        const auto px=static_cast<int>(u/rotation_two),py=static_cast<int>(v/rotation_two);
                        const auto sx=table?source_x[px]:ix(px),sy=table?source_y[py]:iy(py);
                        sprite_over(source.pixels[static_cast<std::size_t>(sy)*source.width+sx],*out,s.opacity);
                    }
                    if(first==clip.x1)first=x;
                    last=x;
                }
                ++out;u+=2*turn.cosine;v-=2*turn.sine;
            }
            if(first<=last){
                min_x=std::min(min_x,first);max_x=std::max(max_x,last);
                min_y=std::min(min_y,y);max_y=y;
            }
            row_u+=2*turn.sine;row_v+=2*turn.cosine;
        }
        if(min_x>max_x||min_y>max_y)continue;
        if(!damage)damage=UiDamage{min_x,min_y,max_x-min_x+1,max_y-min_y+1};
        else{
            const int left=std::min(damage->x,min_x),top=std::min(damage->y,min_y);
            const int right=std::max(damage->x+damage->width,max_x+1),bottom=std::max(damage->y+damage->height,max_y+1);
            damage=UiDamage{left,top,right-left,bottom-top};
        }
    }
    if(damage)d.mark_ui(damage);
}
}
void blit_rotated_sprites(Handle dst,Handle src,std::span<const RotatedSprite> sprites){
    if(sprites.size()>max_sprite_commands)throw std::runtime_error("Rotated sprite batch capacity exceeded.");
    auto& e=engine();std::lock_guard lock(e.mutex);auto& d=e.get(dst);const auto& source=e.get(src);
    if(dst==src)throw std::runtime_error("Rotated sprite batch requires distinct canvases.");
    blit_rotated_sprites_locked(d,source,sprites);
}
namespace {
Vec2 transform_camera2(const Camera2& camera,int width,int height,double co,double si,Vec2 p,bool inverse){
    if(!std::isfinite(p.x)||!std::isfinite(p.y))throw std::runtime_error("2D camera coordinates must be finite.");
    const double half_w=width*0.5,half_h=height*0.5;
    Vec2 result;
    if(inverse){
        const double x=(p.x-half_w)/camera.zoom,y=(p.y-half_h)/camera.zoom;
        result={camera.center.x+co*x+si*y,camera.center.y-si*x+co*y};
    }else{
        const double x=p.x-camera.center.x,y=p.y-camera.center.y;
        result={half_w+(co*x-si*y)*camera.zoom,half_h+(si*x+co*y)*camera.zoom};
    }
    if(!std::isfinite(result.x)||!std::isfinite(result.y))throw std::runtime_error("2D camera coordinate overflow.");
    return result;
}
Vec2 transform_camera2(const Canvas& c,Vec2 p,bool inverse){
    return transform_camera2(c.camera2,c.width,c.height,c.camera2_cos,c.camera2_sin,p,inverse);
}
std::pair<double,double> camera2_rotation(double zoom,double angle_degrees){
    if(!std::isfinite(zoom)||zoom<1e-6||zoom>1e6||!std::isfinite(angle_degrees))
        throw std::runtime_error("2D camera requires finite angle and zoom in 1e-6..1e6.");
    const auto angle=std::remainder(angle_degrees,360.0);
    double co=0,si=0;
    if(angle==0)co=1;
    else if(angle==90)si=1;
    else if(angle==-90)si=-1;
    else if(std::abs(angle)==180)co=-1;
    else {const auto radians=angle*std::numbers::pi/180.0;co=std::cos(radians);si=std::sin(radians);}
    return {co,si};
}
void validate_camera2_center(Vec2 center){
    if(!std::isfinite(center.x)||!std::isfinite(center.y))throw std::runtime_error("2D camera center must be finite.");
}
}
void set_camera2(Handle id,const Camera2& camera){
    validate_camera2_center(camera.center);const auto [co,si]=camera2_rotation(camera.zoom,camera.angle_degrees);
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    c.camera2=camera;c.camera2_cos=co;c.camera2_sin=si;
}
Camera2 camera2(Handle id){
    auto& e=engine();std::lock_guard lock(e.mutex);return e.get(id).camera2;
}
void pan_camera2(Handle id,Vec2 delta){
    validate_camera2_center(delta);
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    const double x=delta.x/c.camera2.zoom,y=delta.y/c.camera2.zoom;
    const auto co=c.camera2_cos,si=c.camera2_sin;
    const Vec2 center{c.camera2.center.x-(co*x+si*y),c.camera2.center.y-(-si*x+co*y)};
    validate_camera2_center(center);c.camera2.center=center;
}
void adjust_camera2_at(Handle id,Vec2 anchor,double zoom,double angle_degrees){
    const auto [co,si]=camera2_rotation(zoom,angle_degrees);
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    const auto world=transform_camera2(c,anchor,true);
    const double x=(anchor.x-c.width*0.5)/zoom,y=(anchor.y-c.height*0.5)/zoom;
    const Vec2 center{world.x-(co*x+si*y),world.y-(-si*x+co*y)};
    validate_camera2_center(center);c.camera2={center,zoom,angle_degrees};c.camera2_cos=co;c.camera2_sin=si;
}
Vec2 project2(Handle id,Vec2 point){
    auto& e=engine();std::lock_guard lock(e.mutex);return transform_camera2(e.get(id),point,false);
}
Vec2 unproject2(Handle id,Vec2 point){
    auto& e=engine();std::lock_guard lock(e.mutex);return transform_camera2(e.get(id),point,true);
}
std::vector<Vec2> project2_batch(Handle id,std::span<const Vec2> points,bool inverse){
    if(points.size()>max_camera2_points)throw std::runtime_error("2D camera point batch exceeds 65536.");
    Camera2 camera;int width,height;double co,si;
    {
        auto& e=engine();std::lock_guard lock(e.mutex);const auto& c=e.get(id);
        camera=c.camera2;width=c.width;height=c.height;co=c.camera2_cos;si=c.camera2_sin;
    }
    std::vector<Vec2> result;result.reserve(points.size());
    for(auto point:points)result.push_back(transform_camera2(camera,width,height,co,si,point,inverse));
    return result;
}
std::size_t blit_world_sprites(Handle dst,Handle src,std::span<const WorldSprite> sprites){
    if(sprites.size()>max_sprite_commands)throw std::runtime_error("World sprite batch capacity exceeded.");
    auto& e=engine();std::lock_guard lock(e.mutex);auto& d=e.get(dst);const auto& source=e.get(src);
    if(dst==src)throw std::runtime_error("World sprite batch requires distinct canvases.");
    // Most 2D game batches (and sparse visible subsets) fit on the stack.
    // Spill only for the 129th visible sprite, after culling; preserve order.
    std::array<RotatedSprite,128> small;
    std::size_t count=0;
    std::vector<RotatedSprite> spill;
    const auto append=[&](RotatedSprite item){
        if(count<small.size()){small[count++]=item;return;}
        if(spill.empty()){
            spill.reserve(std::min<std::size_t>(sprites.size(),small.size()*2));
            spill.insert(spill.end(),small.begin(),small.end());
        }
        spill.push_back(item);++count;
    };
    const auto camera_angle=std::remainder(d.camera2.angle_degrees,360.0);
    for(const auto& w:sprites){
        validate_sprite(source,{w.sx,w.sy,w.sw,w.sh,0,0,1,1,w.opacity});
        if(!std::isfinite(w.width)||!std::isfinite(w.height)||w.width<=0||w.height<=0||
           !std::isfinite(w.degrees)||std::abs(w.degrees)>1e9)
            throw std::runtime_error("World sprite requires positive finite size and finite angle.");
        const auto center=transform_camera2(d,w.center,false);
        const auto width=w.width*d.camera2.zoom,height=w.height*d.camera2.zoom;
        if(!std::isfinite(width)||!std::isfinite(height)||width>4096||height>4096)
            throw std::runtime_error("Projected sprite size exceeds 4096 pixels.");
        const int iw=static_cast<int>(std::lround(width)),ih=static_cast<int>(std::lround(height));
        if(!iw||!ih||!w.opacity)continue;
        // Conservative circular bound covers rotation and half-pixel rounding.
        const auto radius=std::hypot(static_cast<double>(iw),static_cast<double>(ih))*0.5+2.0;
        if(center.x< -radius||center.x>d.width+radius||center.y< -radius||center.y>d.height+radius)continue;
        const int x=static_cast<int>(std::lround(center.x-iw*0.5)),y=static_cast<int>(std::lround(center.y-ih*0.5));
        const auto angle=std::remainder(std::remainder(w.degrees,360.0)+camera_angle,360.0);
        append({{w.sx,w.sy,w.sw,w.sh,x,y,iw,ih,w.opacity,w.flip_x,w.flip_y},angle,w.smooth});
    }
    const auto projected=spill.empty()?std::span<const RotatedSprite>(small.data(),count):std::span<const RotatedSprite>(spill);
    blit_rotated_sprites_locked(d,source,projected);
    return count;
}
std::size_t draw_world_tilemap(Handle dst,Handle id,int x,int y,int width,int height,std::uint8_t opacity){
    if(width<1||width>4096||height<1||height>4096)throw std::runtime_error("Invalid world tile size.");
    auto& e=engine();std::lock_guard lock(e.mutex);const auto& map=e.get_tilemap(id);
    if(dst==map.atlas)throw std::runtime_error("Tile map requires distinct atlas and destination.");
    auto& d=e.get(dst);const auto& source=e.get(map.atlas);
    if(source.width!=map.atlas_width||source.height!=map.atlas_height)
        throw std::runtime_error("Tile atlas dimensions changed; recreate the map.");
    if(!opacity)return 0;
    const auto& camera=d.camera2;const double co=d.camera2_cos,si=d.camera2_sin;
    const double hw=d.width*0.5,hh=d.height*0.5,cx=camera.center.x-x,cy=camera.center.y-y;
    const double map_w=static_cast<double>(width)*map.columns,map_h=static_cast<double>(height)*map.rows;
    // Reject the entire map using a conservative inverse viewport AABB. This
    // also bounds camera offset before projecting the map into screen space.
    const double dx=(std::abs(co)*hw+std::abs(si)*hh)/camera.zoom;
    const double dy=(std::abs(si)*hw+std::abs(co)*hh)/camera.zoom;
    if(cx+dx<=0||cy+dy<=0||cx-dx>=map_w||cy-dy>=map_h)return 0;
    const std::array<Vec2,4> corners{{{0,0},{map_w,0},{0,map_h},{map_w,map_h}}};
    double min_x=d.width,max_x=0,min_y=d.height,max_y=0;
    for(const auto p:corners){const double qx=p.x-cx,qy=p.y-cy;
        const double u=hw+(co*qx-si*qy)*camera.zoom,v=hh+(si*qx+co*qy)*camera.zoom;
        min_x=std::min(min_x,u);max_x=std::max(max_x,u);min_y=std::min(min_y,v);max_y=std::max(max_y,v);}
    // Extra pixel on either side avoids losing edge samples to FP rounding.
    const auto lower=[](double value,int limit){return static_cast<int>(std::clamp(std::floor(value)-1.0,0.0,static_cast<double>(limit)));};
    const auto upper=[](double value,int limit){return static_cast<int>(std::clamp(std::ceil(value)+1.0,0.0,static_cast<double>(limit)));};
    const int left=lower(min_x,d.width),right=upper(max_x,d.width),top=lower(min_y,d.height),bottom=upper(max_y,d.height);
    int paint_left=right,paint_right=left-1,paint_top=bottom,paint_bottom=top-1;
    std::size_t count=0;
    // Inverse sample each covered screen pixel once; no per-tile overdraw,
    // no seams from independently rounded sprite rectangles, no allocation.
    for(int py=top;py<bottom;++py){
        const double sy=(py+0.5-hh)/camera.zoom;
        auto* out=d.pixels.data()+static_cast<std::size_t>(py)*d.width+left;
        for(int px=left;px<right;++px,++out){
            const double sx=(px+0.5-hw)/camera.zoom;
            const double wx=cx+co*sx+si*sy,wy=cy-si*sx+co*sy;
            if(wx<0||wy<0||wx>=map_w||wy>=map_h)continue;
            const double gx=wx/width,gy=wy/height;
            const int col=std::min(map.columns-1,static_cast<int>(gx)),row=std::min(map.rows-1,static_cast<int>(gy));
            const auto cell=map.tiles[static_cast<std::size_t>(row)*map.columns+col];
            if(cell==std::numeric_limits<std::uint32_t>::max())continue;
            const int ix=std::clamp(static_cast<int>((gx-col)*map.tile_width),0,map.tile_width-1);
            const int iy=std::clamp(static_cast<int>((gy-row)*map.tile_height),0,map.tile_height-1);
            const int tx=static_cast<int>(cell%map.atlas_cols)*map.tile_width+ix;
            const int ty=static_cast<int>(cell/map.atlas_cols)*map.tile_height+iy;
            sprite_over(source.pixels[static_cast<std::size_t>(ty)*source.width+tx],*out,opacity);
            paint_left=std::min(paint_left,px);paint_right=std::max(paint_right,px);
            paint_top=std::min(paint_top,py);paint_bottom=std::max(paint_bottom,py);++count;
        }
    }
    if(count)d.mark_ui(UiDamage{paint_left,paint_top,paint_right-paint_left+1,paint_bottom-paint_top+1});
    return count;
}
void set_camera(Handle id,const Camera& camera) {
    View view=make_view(camera);
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get_write(id);
    c.view=view;c.reset_depth();
}
bool set_backface_culling(Handle id,bool enabled){
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    if(c.cull_backfaces==enabled)return false;
    c.cull_backfaces=enabled;return true;
}
bool backface_culling(Handle id){
    auto& e=engine();std::lock_guard lock(e.mutex);return e.get(id).cull_backfaces;
}
bool set_texture_smoothing(Handle id,bool enabled){
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    if(c.smooth_textures==enabled)return false;
    c.smooth_textures=enabled;return true;
}
bool texture_smoothing(Handle id){
    auto& e=engine();std::lock_guard lock(e.mutex);return e.get(id).smooth_textures;
}
bool set_triangle_profiling(Handle id,bool enabled){
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    if(static_cast<bool>(c.triangle_stats)==enabled)return false;
    if(enabled)c.triangle_stats=std::make_unique<TriangleProfileStats>(TriangleProfileStats{true});
    else c.triangle_stats.reset();
    return true;
}
TriangleProfileStats triangle_profile(Handle id){
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    return c.triangle_stats?*c.triangle_stats:TriangleProfileStats{};
}
bool reset_triangle_profile(Handle id){
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get(id);
    if(!c.triangle_stats)return false;
    *c.triangle_stats=TriangleProfileStats{true};return true;
}
namespace {
std::optional<Vec3> project3_view(const View& v,int width,int height,Vec3 point) {
    const auto p=view_space(v,point);
    if(p.z<v.near_plane||p.z>v.far_plane)return std::nullopt;
    return screen_space(v,width,height,p);
}
void validate_screen3(Vec3 screen){
    if(!std::isfinite(screen.x)||!std::isfinite(screen.y)||!std::isfinite(screen.z))
        throw std::runtime_error("Screen coordinates and depth must be finite.");
}
std::optional<Vec3> unproject3_view(const View& v,int width,int height,Vec3 screen) {
    if(screen.z<v.near_plane||screen.z>v.far_plane)return std::nullopt;
    const double half_y=v.ortho_half_height>0?v.ortho_half_height:screen.z*v.tan_y;
    const double world_per_pixel=half_y/(0.5*height);
    const double x=(screen.x-0.5*width)*world_per_pixel;
    const double y=(0.5*height-screen.y)*world_per_pixel;
    const Vec3 world=plus(v.eye,plus(scale(v.right,x),plus(scale(v.up,y),scale(v.forward,screen.z))));
    if(!valid_component(world.x)||!valid_component(world.y)||!valid_component(world.z))return std::nullopt;
    return world;
}
std::optional<double> depth_at_locked(const Canvas& c,int x,int y){
    if(x<0||y<0||x>=c.width||y>=c.height||c.depth.empty())return std::nullopt;
    const auto reciprocal=c.depth[static_cast<std::size_t>(y)*c.width+x];
    if(!(reciprocal>0)||!std::isfinite(reciprocal))return std::nullopt;
    // Float storage can round a sample just beyond a clipping plane.
    return std::clamp(1.0/static_cast<double>(reciprocal),c.view.near_plane,c.view.far_plane);
}
}
std::optional<Vec3> project3(Handle id,Vec3 point) {
    validate(point);
    auto& e=engine();std::lock_guard lock(e.mutex);const auto& c=e.get(id);
    return project3_view(c.view,c.width,c.height,point);
}
std::optional<Vec3> unproject3(Handle id,Vec3 screen) {
    validate_screen3(screen);
    auto& e=engine();std::lock_guard lock(e.mutex);const auto& c=e.get(id);
    return unproject3_view(c.view,c.width,c.height,screen);
}
std::vector<std::optional<Vec3>> project3_batch(Handle id,std::span<const Vec3> points,bool inverse){
    if(points.size()>max_camera3_points)throw std::runtime_error("3D camera point batch exceeds 65536.");
    if(inverse){for(const auto p:points)validate_screen3(p);}
    else{for(const auto p:points)validate(p);}
    View view;int width,height;
    {
        auto& e=engine();std::lock_guard lock(e.mutex);const auto& c=e.get(id);
        view=c.view;width=c.width;height=c.height;
    }
    // No canvas references escape the lock; long batches need not block drawing,
    // resizing or camera changes after the coherent snapshot is acquired.
    std::vector<std::optional<Vec3>> result;result.reserve(points.size());
    if(inverse){for(const auto p:points)result.push_back(unproject3_view(view,width,height,p));}
    else{for(const auto p:points)result.push_back(project3_view(view,width,height,p));}
    return result;
}
std::optional<double> depth_at(Handle id,int x,int y){
    auto& e=engine();std::lock_guard lock(e.mutex);return depth_at_locked(e.get(id),x,y);
}
std::optional<Vec3> surface_point3(Handle id,int x,int y){
    auto& e=engine();std::lock_guard lock(e.mutex);const auto& c=e.get(id);
    const auto depth=depth_at_locked(c,x,y);
    return depth?unproject3_view(c.view,c.width,c.height,{x+0.5,y+0.5,*depth}):std::nullopt;
}
std::vector<std::optional<Vec3>> surface_point3_batch(Handle id,std::span<const std::array<int,2>> pixels){
    if(pixels.size()>max_camera3_points)throw std::runtime_error("3D surface point batch exceeds 65536.");
    std::vector<std::optional<Vec3>> result;result.reserve(pixels.size());
    View view;int width,height;
    {
        auto& e=engine();std::lock_guard lock(e.mutex);const auto& c=e.get(id);
        view=c.view;width=c.width;height=c.height;
        // Reuse the final buffer as a bounded depth sample buffer, then
        // unproject outside the engine lock. No canvas references escape.
        for(const auto& pixel:pixels){
            const auto depth=depth_at_locked(c,pixel[0],pixel[1]);
            result.push_back(depth?std::optional<Vec3>{Vec3{pixel[0]+0.5,pixel[1]+0.5,*depth}}:std::nullopt);
        }
    }
    for(auto& point:result)if(point)point=unproject3_view(view,width,height,*point);
    return result;
}
void line3(Handle id,Vec3 a,Vec3 b,Color color) {
    validate(a);validate(b);
    auto& e=engine();std::lock_guard lock(e.mutex);draw_line3(e.get_write(id),a,b,color);
}
void triangle3(Handle id,Vec3 a,Vec3 b,Vec3 c0,Color color) {
    validate(a);validate(b);validate(c0);
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get_write(id);
    draw_triangle(c,{a},{b},{c0},color);
}
void mesh3(Handle id,std::span<const Vec3> vertices,std::span<const MeshFace> faces) {
    validate_mesh(vertices,faces);
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get_write(id);
    for(const auto& f:faces)
        draw_triangle(c,{vertices[f.indices[0]]},{vertices[f.indices[1]]},{vertices[f.indices[2]]},f.color);
}
namespace {
template<class T> void limit_vertex_capacity(std::vector<T>& values){
    // Do not retain a caller's excess capacity beyond the per-array limit.
    if(values.capacity()>max_mesh_vertices){
        std::vector<T> compact(values.begin(),values.end());values.swap(compact);
    }
}
std::array<std::uint16_t,3> compact_indices(const std::array<std::size_t,3>& indices){
    return {static_cast<std::uint16_t>(indices[0]),static_cast<std::uint16_t>(indices[1]),
            static_cast<std::uint16_t>(indices[2])};
}
template<class Mesh> Handle store_mesh(Mesh mesh){
    const auto bytes=mesh.bytes();
    auto& e=engine();std::lock_guard lock(e.mutex);
    if(e.meshes.size()+e.meshes4.size()>=max_retained_meshes||bytes>max_retained_mesh_bytes-e.mesh_bytes)
        throw std::runtime_error("Retained mesh capacity exceeded.");
    if(e.next==0||e.next>static_cast<Handle>(std::numeric_limits<int>::max()))
        throw std::runtime_error("Graphics handle space exhausted.");
    const auto id=e.next++;
    if constexpr(std::is_same_v<Mesh,RetainedMesh3>)e.meshes.emplace(id,std::move(mesh));
    else e.meshes4.emplace(id,std::move(mesh));
    e.mesh_bytes+=bytes;
    return id;
}
}
Handle create_mesh3(std::vector<Vec3> vertices,std::vector<MeshFace> faces){
    validate_mesh(std::span<const Vec3>(vertices),std::span<const MeshFace>(faces));
    limit_vertex_capacity(vertices);
    RetainedMesh3 mesh;
    mesh.vertices=std::move(vertices);mesh.prepare_bounds(faces.size());
    auto& solid=std::get<std::vector<CompactMeshFace>>(mesh.geometry);
    solid.reserve(faces.size());
    for(const auto& f:faces)solid.push_back({compact_indices(f.indices),f.color});
    return store_mesh(std::move(mesh));
}
Handle create_box3(Vec3 half_extents,Color color){
    auto g=primitives::box(half_extents,color);return create_mesh3(std::move(g.vertices),std::move(g.faces));
}
Handle create_sphere3(double radius,unsigned segments,unsigned stacks,Color color){
    auto g=primitives::sphere(radius,segments,stacks,color);return create_mesh3(std::move(g.vertices),std::move(g.faces));
}
Handle create_frustum3(double bottom,double top,double half_height,unsigned segments,Color color){
    auto g=primitives::frustum(bottom,top,half_height,segments,color);return create_mesh3(std::move(g.vertices),std::move(g.faces));
}
Handle create_simplex4(double radius,Color color){
    auto g=primitives::simplex(radius,color);return create_mesh4(std::move(g.vertices),std::move(g.faces));
}
Handle create_cross_polytope4(double radius,Color color){
    auto g=primitives::cross_polytope(radius,color);return create_mesh4(std::move(g.vertices),std::move(g.faces));
}
Handle create_heightfield3(unsigned columns,unsigned rows,double spacing,std::span<const double> heights,Color color){
    auto g=primitives::heightfield(columns,rows,spacing,heights,color);return create_mesh3(std::move(g.vertices),std::move(g.faces));
}
Handle create_torus3(double major,double minor,unsigned segments,unsigned rings,Color color){
    auto g=primitives::torus(major,minor,segments,rings,color);return create_mesh3(std::move(g.vertices),std::move(g.faces));
}
Handle create_duoprism4(double radius_a,double radius_b,unsigned sides_a,unsigned sides_b,Color color){
    auto g=primitives::duoprism(radius_a,radius_b,sides_a,sides_b,color);return create_mesh4(std::move(g.vertices),std::move(g.faces));
}
Handle create_tesseract4(Vec4 half_extents,Color color){
    auto g=primitives::tesseract(half_extents,color);return create_mesh4(std::move(g.vertices),std::move(g.faces));
}
Handle create_textured_mesh3(std::vector<Vec3> vertices,std::vector<Vec2> uvs,
                             std::vector<TexturedMeshFace> faces){
    validate_textured_mesh(vertices,uvs,faces);
    limit_vertex_capacity(vertices);limit_vertex_capacity(uvs);
    RetainedMesh3 mesh;mesh.vertices=std::move(vertices);mesh.prepare_bounds(faces.size());
    auto& textured=mesh.geometry.emplace<RetainedTextureGeometry>();
    textured.uvs=std::move(uvs);textured.faces.reserve(faces.size());
    for(const auto& f:faces)
        textured.faces.push_back({compact_indices(f.indices),compact_indices(f.uv_indices),f.tint});
    return store_mesh(std::move(mesh));
}
void close_mesh3(Handle id){
    auto& e=engine();std::lock_guard lock(e.mutex);
    const auto& m=e.get_mesh(id);
    e.mesh_bytes-=m.bytes();e.meshes.erase(id);
    if(e.meshes.empty()){std::vector<Vec3>().swap(e.mesh_view_scratch);std::vector<Vec3>().swap(e.mesh_smooth_scratch);}
}
Mesh3Stats mesh3_stats(Handle id){
    auto& e=engine();std::lock_guard lock(e.mutex);const auto& m=e.get_mesh(id);
    if(const auto* solid=std::get_if<std::vector<CompactMeshFace>>(&m.geometry))
        return {m.vertices.size(),solid->size(),m.bytes(),0,false};
    const auto& textured=std::get<RetainedTextureGeometry>(m.geometry);
    return {m.vertices.size(),textured.faces.size(),m.bytes(),textured.uvs.size(),true};
}
MeshResourceStats mesh_resources(){
    auto& e=engine();std::lock_guard lock(e.mutex);
    return {e.meshes.size()+e.meshes4.size(),e.mesh_bytes,
            (e.mesh_view_scratch.capacity()+e.mesh_smooth_scratch.capacity())*sizeof(Vec3)+e.mesh4_scratch.capacity()*sizeof(Vec4)+
            e.mesh4_pick_scratch.capacity()*sizeof(MeshPick4Homogeneous)};
}
void textured_mesh3(Handle dst,Handle src,std::span<const Vec3> points,
                    std::span<const Vec2> uvs,std::span<const TexturedMeshFace> faces) {
    validate_textured_mesh(points,uvs,faces);
    auto& e=engine();std::lock_guard lock(e.mutex);
    auto& c=e.get(dst);const auto& texture=e.get(src);
    if(dst==src)throw std::runtime_error("Texture and destination must be distinct canvases.");
    c.mark_external();
    for(const auto& f:faces)
        draw_triangle(c,{points[f.indices[0]],uvs[f.uv_indices[0]]},
                      {points[f.indices[1]],uvs[f.uv_indices[1]]},
                      {points[f.indices[2]],uvs[f.uv_indices[2]]},f.tint,&texture);
}
void textured_triangle3(Handle dst,Handle src,Vec3 a,Vec3 b,Vec3 c0,
                        Vec2 ua,Vec2 ub,Vec2 uc,Color tint) {
    validate(a);validate(b);validate(c0);
    for(auto uv:{ua,ub,uc})if(!valid_component(uv.x)||!valid_component(uv.y))
        throw std::runtime_error("Texture coordinates must be finite and within +/-1e9.");
    auto& e=engine();std::lock_guard lock(e.mutex);
    auto& c=e.get_write(dst);const auto& tex=e.get(src);
    if(dst==src)throw std::runtime_error("Texture and destination must be distinct canvases.");
    draw_triangle(c,{a,ua},{b,ub},{c0,uc},tint,&tex);
}
namespace {
Vec3 checked_light(Vec3 direction,double ambient){
    validate(direction);
    if(!std::isfinite(ambient)||ambient<0||ambient>1)
        throw std::runtime_error("Ambient light must be in 0..1.");
    return unit(direction);
}
Color shade_face(Vec3 a,Vec3 b,Vec3 c,Vec3 unit_light,double ambient,Color base){
    if(ambient==1)return base;
    const auto normal=cross(minus(b,a),minus(c,a));
    const double magnitude=std::hypot(normal.x,normal.y,normal.z);
    const double diffuse=magnitude>0?std::clamp(dot({normal.x/magnitude,normal.y/magnitude,normal.z/magnitude},unit_light),0.,1.):0.;
    const double intensity=ambient+(1-ambient)*diffuse;
    auto shade=[=](uint8_t channel){return static_cast<uint8_t>(std::lround(channel*intensity));};
    return {shade(base.r),shade(base.g),shade(base.b),base.a};
}
Vec3 light_in_view(const View& view,Vec3 unit_light){
    // Rotate the direction, without camera translation.
    return {dot(unit_light,view.right),dot(unit_light,view.up),dot(unit_light,view.forward)};
}
}
Color light3(Vec3 a,Vec3 b,Vec3 c,Vec3 direction,double ambient,Color base) {
    validate(a);validate(b);validate(c);
    return shade_face(a,b,c,checked_light(direction,ambient),ambient,base);
}

Vec3 rotate3(Vec3 p,int axis,double radians) {
    validate(p);
    if(axis<0||axis>2||!valid_component(radians))throw std::runtime_error("Invalid 3D rotation axis or angle.");
    std::array<double,3> v{p.x,p.y,p.z};
    const int a=(axis+1)%3,b=(axis+2)%3;
    const double x=v[a],y=v[b],c=std::cos(radians),s=std::sin(radians);
    v[a]=x*c-y*s;v[b]=x*s+y*c;
    return {v[0],v[1],v[2]};
}
Vec4 rotate4(Vec4 p,int axis_a,int axis_b,double radians) {
    validate(p);
    if(axis_a<0||axis_a>3||axis_b<0||axis_b>3||axis_a==axis_b||!valid_component(radians))
        throw std::runtime_error("4D rotation requires distinct axes 0..3 and a finite angle.");
    std::array<double,4> v{p.x,p.y,p.z,p.w};
    const double x=v[axis_a],y=v[axis_b],c=std::cos(radians),s=std::sin(radians);
    v[axis_a]=x*c-y*s;v[axis_b]=x*s+y*c;
    return {v[0],v[1],v[2],v[3]};
}
namespace {
struct PlaneRotation {
    std::size_t a,b;
    double cosine,sine;
    bool enabled;
    void apply(std::array<double,4>& v) const {
        if(!enabled)return;
        const double x=v[a],y=v[b];
        v[a]=x*cosine-y*sine;
        v[b]=x*sine+y*cosine;
    }
};
PlaneRotation plane_rotation(std::size_t a,std::size_t b,double radians) {
    if(!valid_component(radians))throw std::runtime_error("Transform angle must be finite and within +/-1e9.");
    return {a,b,std::cos(radians),std::sin(radians),radians!=0};
}
std::array<PlaneRotation,3> model_rotations(Vec3 scales,Vec3 radians,Vec3 translation){
    validate(scales);validate(translation);validate(radians);
    return {plane_rotation(1,2,radians.x),plane_rotation(2,0,radians.y),plane_rotation(0,1,radians.z)};
}
Vec3 model_point(Vec3 point,Vec3 scales,const std::array<PlaneRotation,3>& rotations,Vec3 translation){
    std::array<double,4> v{point.x*scales.x,point.y*scales.y,point.z*scales.z,0};
    for(const auto& rotation:rotations)rotation.apply(v);
    const Vec3 transformed{v[0]+translation.x,v[1]+translation.y,v[2]+translation.z};
    validate(transformed);
    return transformed;
}
}
std::vector<Vec3> transform3(std::span<const Vec3> vertices,Vec3 scales,Vec3 radians,Vec3 translation) {
    if(vertices.size()>max_mesh_vertices)throw std::runtime_error("Transform exceeds vertex capacity.");
    const auto rotations=model_rotations(scales,radians,translation);
    std::vector<Vec3> output;
    output.reserve(vertices.size());
    for(auto point:vertices){
        validate(point);
        output.push_back(model_point(point,scales,rotations,translation));
    }
    return output;
}
namespace {
// Transform eight corners only for dense immutable geometry. If a corner
// lies outside the supported model coordinate range, fall back to the
// normal vertex validation: an AABB corner need not be a real vertex.
std::optional<MeshBounds3> transformed_mesh_bounds(const Canvas& canvas,const RetainedMesh3& mesh,
        Vec3 scales,const std::array<PlaneRotation,3>& rotations,Vec3 translation){
    if(!mesh.bounds)return std::nullopt;
    MeshBounds3 b{};const auto& local=*mesh.bounds;
    try{
        for(unsigned i=0;i<8;++i){
            const Vec3 p{i&1?local.hi.x:local.lo.x,i&2?local.hi.y:local.lo.y,i&4?local.hi.z:local.lo.z};
            const auto world=model_point(p,scales,rotations,translation);
            // At the validation limit, preserve exact per-vertex diagnostics.
            if(std::max({std::abs(world.x),std::abs(world.y),std::abs(world.z)})>1e9-1)return std::nullopt;
            const auto v=view_space(canvas.view,world);
            if(!i)b={v,v};else{
                b.lo={std::min(b.lo.x,v.x),std::min(b.lo.y,v.y),std::min(b.lo.z,v.z)};
                b.hi={std::max(b.hi.x,v.x),std::max(b.hi.y,v.y),std::max(b.hi.z,v.z)};
            }
        }
    }catch(const std::runtime_error&){return std::nullopt;}
    // Conservative numerical margin for model/view transforms and grazing
    // boundaries. False positives only keep the original exact path.
    const double pad=1e-10*std::max({1.,std::abs(b.lo.x),std::abs(b.lo.y),std::abs(b.lo.z),std::abs(b.hi.x),std::abs(b.hi.y),std::abs(b.hi.z)});
    b.lo=minus(b.lo,{pad,pad,pad});b.hi=plus(b.hi,{pad,pad,pad});return b;
}
bool bounds_outside_view(const Canvas& c,const MeshBounds3& b){
    const auto& v=c.view;
    if(b.hi.z<v.near_plane||b.lo.z>v.far_plane)return true;
    const double y=v.ortho_half_height>0?v.ortho_half_height:b.hi.z*v.tan_y;
    const double x=y*static_cast<double>(c.width)/c.height;
    return b.hi.x < -x||b.lo.x>x||b.hi.y < -y||b.lo.y>y;
}
bool bounds_intersect_ray(const MeshBounds3& b,Vec3 origin,Vec3 direction,double lo,double hi){
    const auto slab=[&](double mn,double mx,double o,double d){
        if(d==0)return o>=mn&&o<=mx;
        double a=(mn-o)/d,z=(mx-o)/d;if(a>z)std::swap(a,z);
        lo=std::max(lo,a);hi=std::min(hi,z);return lo<=hi;
    };
    return slab(b.lo.x,b.hi.x,origin.x,direction.x)&&slab(b.lo.y,b.hi.y,origin.y,direction.y)&&slab(b.lo.z,b.hi.z,origin.z,direction.z);
}
const std::vector<Vec3>& prepare_mesh_view(Engine& e,const Canvas& canvas,const RetainedMesh3& mesh,
                                           Vec3 scales,const std::array<PlaneRotation,3>& rotations,Vec3 translation){
    auto& scratch=e.mesh_view_scratch;
    // Input geometry and indices were validated at creation. Complete all
    // model transforms before any destination mutation; reuse shared vertices.
    if(scratch.capacity()<mesh.vertices.size())scratch.reserve(mesh.vertices.size());
    scratch.resize(mesh.vertices.size());
    for(std::size_t i=0;i<mesh.vertices.size();++i)
        scratch[i]=view_space(canvas.view,model_point(mesh.vertices[i],scales,rotations,translation));
    return scratch;
}
}
void draw_mesh3(Handle dst,Handle id,Vec3 scales,Vec3 radians,Vec3 translation){
    const auto rotations=model_rotations(scales,radians,translation);
    auto& e=engine();std::lock_guard lock(e.mutex);
    auto& canvas=e.get(dst);const auto& mesh=e.get_mesh(id);
    const auto* faces=std::get_if<std::vector<CompactMeshFace>>(&mesh.geometry);
    if(!faces)throw std::runtime_error("Colored mesh draw requires a colored retained mesh.");
    if(const auto bounds=transformed_mesh_bounds(canvas,mesh,scales,rotations,translation);bounds&&bounds_outside_view(canvas,*bounds)){
        canvas.mark_external();return;
    }
    const auto& scratch=prepare_mesh_view(e,canvas,mesh,scales,rotations,translation);
    canvas.mark_external();
    for(const auto& f:*faces)
        draw_triangle_view(canvas,{scratch[f.indices[0]]},{scratch[f.indices[1]]},
                           {scratch[f.indices[2]]},f.color);
}
void draw_mesh3_lit(Handle dst,Handle id,Vec3 scales,Vec3 radians,Vec3 translation,Vec3 direction,double ambient){
    const auto l=checked_light(direction,ambient);
    if(ambient==1){draw_mesh3(dst,id,scales,radians,translation);return;}
    const auto rotations=model_rotations(scales,radians,translation);
    auto& e=engine();std::lock_guard lock(e.mutex);
    auto& canvas=e.get(dst);const auto& mesh=e.get_mesh(id);
    const auto* faces=std::get_if<std::vector<CompactMeshFace>>(&mesh.geometry);
    if(!faces)throw std::runtime_error("Colored mesh draw requires a colored retained mesh.");
    if(const auto bounds=transformed_mesh_bounds(canvas,mesh,scales,rotations,translation);bounds&&bounds_outside_view(canvas,*bounds)){
        canvas.mark_external();return;
    }
    const auto& scratch=prepare_mesh_view(e,canvas,mesh,scales,rotations,translation);
    const auto view_light=light_in_view(canvas.view,l);
    canvas.mark_external();
    for(const auto& f:*faces){
        const auto a=scratch[f.indices[0]],b=scratch[f.indices[1]],c=scratch[f.indices[2]];
        draw_triangle_view(canvas,{a},{b},{c},shade_face(a,b,c,view_light,ambient,f.color));
    }
}
namespace {
void prepare_smooth_normals(Engine& e,const std::vector<Vec3>& points,
                            const std::vector<CompactMeshFace>& faces,Vec3 l,double ambient){
    auto& normals=e.mesh_smooth_scratch;normals.assign(points.size(),Vec3{0,0,0});
    for(const auto& f:faces){
        const auto a=points[f.indices[0]],b=points[f.indices[1]],c=points[f.indices[2]];
        const auto n=cross(minus(b,a),minus(c,a));
        for(const auto index:f.indices)normals[index]=plus(normals[index],n);
    }
    // Reuse x component for scalar intensity after normal accumulation.
    // View-space face areas correctly follow nonuniform/mirrored scales.
    for(auto& n:normals){
        const double magnitude=std::hypot(n.x,n.y,n.z);
        const double diffuse=magnitude>0&&std::isfinite(magnitude)?std::clamp(dot({n.x/magnitude,n.y/magnitude,n.z/magnitude},l),0.0,1.0):0.;
        n.x=ambient+(1-ambient)*diffuse;
    }
}
void render_smooth_face(Canvas& canvas,const std::vector<Vec3>& points,
                        const std::vector<Vec3>& normals,const CompactMeshFace& f){
    const auto a=f.indices[0],b=f.indices[1],c=f.indices[2];
    draw_triangle_view<true>(canvas,{points[a],{normals[a].x,0}},{points[b],{normals[b].x,0}},{points[c],{normals[c].x,0}},f.color);
}
}
void draw_mesh3_smooth_lit(Handle dst,Handle id,Vec3 scales,Vec3 radians,Vec3 translation,Vec3 direction,double ambient){
    const auto light=checked_light(direction,ambient);
    if(ambient==1){draw_mesh3(dst,id,scales,radians,translation);return;}
    const auto rotations=model_rotations(scales,radians,translation);
    auto& e=engine();std::lock_guard lock(e.mutex);
    auto& canvas=e.get(dst);const auto& mesh=e.get_mesh(id);
    const auto* faces=std::get_if<std::vector<CompactMeshFace>>(&mesh.geometry);
    if(!faces)throw std::runtime_error("Smooth lighting requires a colored retained mesh.");
    if(const auto bounds=transformed_mesh_bounds(canvas,mesh,scales,rotations,translation);bounds&&bounds_outside_view(canvas,*bounds)){
        canvas.mark_external();return;
    }
    const auto& points=prepare_mesh_view(e,canvas,mesh,scales,rotations,translation);
    prepare_smooth_normals(e,points,*faces,light_in_view(canvas.view,light),ambient);
    canvas.mark_external();
    for(const auto& f:*faces)render_smooth_face(canvas,points,e.mesh_smooth_scratch,f);
}
namespace {
struct MeshPickRay3 {Vec3 origin,direction;};
std::optional<MeshPickRay3> mesh_pick_ray(const Canvas& canvas,Vec2 screen){
    if(screen.x<0||screen.x>=canvas.width||screen.y<0||screen.y>=canvas.height)return std::nullopt;
    const auto& view=canvas.view;
    const double nx=(screen.x-0.5*canvas.width)/(0.5*canvas.height),ny=(0.5*canvas.height-screen.y)/(0.5*canvas.height);
    // Parametrize by view-space depth, not Euclidean ray distance; both
    // perspective and parallel cameras therefore share clipping and sorting.
    const Vec3 origin=view.ortho_half_height>0?Vec3{nx*view.ortho_half_height,ny*view.ortho_half_height,0}:Vec3{0,0,0};
    const Vec3 direction=view.ortho_half_height>0?Vec3{0,0,1}:Vec3{nx*view.tan_y,ny*view.tan_y,1};
    return MeshPickRay3{origin,direction};
}
std::optional<MeshPick3> pick_mesh3_locked(Engine& e,const Canvas& canvas,const RetainedMesh3& mesh,
        const MeshPickRay3& ray,Vec3 scales,const std::array<PlaneRotation,3>& rotations,Vec3 translation,
        const std::optional<MeshBounds3>& bounds,double max_depth){
    const auto& view=canvas.view;const auto origin=ray.origin,direction=ray.direction;
    if(bounds&&!bounds_intersect_ray(*bounds,origin,direction,view.near_plane,max_depth))return std::nullopt;
    const auto& points=prepare_mesh_view(e,canvas,mesh,scales,rotations,translation);
    const double direction_norm2=dot(direction,direction);
    constexpr double epsilon=32*std::numeric_limits<double>::epsilon();
    std::optional<MeshPick3> best;
    const auto intersect_face=[&](const auto& f,std::size_t face){
        const auto a=points[f.indices[0]],edge1=minus(points[f.indices[1]],a),edge2=minus(points[f.indices[2]],a);
        const auto p=cross(direction,edge2);const double det=dot(edge1,p);
        // Relative parallel/degenerate rejection, independent of model size.
        if(det*det<=epsilon*epsilon*dot(edge1,edge1)*dot(edge2,edge2)*direction_norm2)return false;
        const auto from=minus(origin,a),q=cross(from,edge1);const double inv=1/det;
        double b=dot(from,p)*inv,c=dot(direction,q)*inv;
        if(b< -epsilon||c< -epsilon||b+c>1+epsilon)return false;
        const double depth=dot(edge2,q)*inv;
        if(depth<view.near_plane||depth>max_depth||(best&&depth>=best->depth))return false;
        b=std::clamp(b,0.0,1.0);c=std::clamp(c,0.0,1.0-b);
        const auto local=plus(origin,scale(direction,depth));
        const auto world=plus(view.eye,plus(scale(view.right,local.x),plus(scale(view.up,local.y),scale(view.forward,local.z))));
        best=MeshPick3{face,depth,world,{1-b-c,b,c},std::nullopt};return true;
    };
    if(const auto* solid=std::get_if<std::vector<CompactMeshFace>>(&mesh.geometry)){
        for(std::size_t i=0;i<solid->size();++i)intersect_face((*solid)[i],i);
    }else{
        const auto& textured=std::get<RetainedTextureGeometry>(mesh.geometry);
        for(std::size_t i=0;i<textured.faces.size();++i){
            const auto& f=textured.faces[i];if(!intersect_face(f,i))continue;
            const auto a=textured.uvs[f.uv_indices[0]],b=textured.uvs[f.uv_indices[1]],c=textured.uvs[f.uv_indices[2]];
            const auto w=best->barycentric;
            best->uv=Vec2{w.x*a.x+w.y*b.x+w.z*c.x,w.x*a.y+w.y*b.y+w.z*c.y};
        }
    }
    return best;
}

}
std::optional<CameraRay3> camera_ray3(Handle id,Vec2 screen){
    if(!std::isfinite(screen.x)||!std::isfinite(screen.y))
        throw std::runtime_error("3D camera ray screen coordinates must be finite.");
    auto& e=engine();std::lock_guard lock(e.mutex);const auto& c=e.get(id);
    const auto ray=mesh_pick_ray(c,screen);if(!ray)return std::nullopt;
    const auto& v=c.view;
    const auto world_vector=[&](Vec3 p){return plus(scale(v.right,p.x),plus(scale(v.up,p.y),scale(v.forward,p.z)));};
    const Vec3 origin=plus(v.eye,world_vector(ray->origin));
    const Vec3 direction=world_vector(ray->direction);
    if(!valid_component(origin.x)||!valid_component(origin.y)||!valid_component(origin.z))
        return std::nullopt;
    return CameraRay3{origin,direction,v.near_plane,v.far_plane};
}
std::optional<MeshPick3> pick_mesh3(Handle dst,Handle id,Vec2 screen,Vec3 scales,Vec3 radians,Vec3 translation){
    if(!std::isfinite(screen.x)||!std::isfinite(screen.y))throw std::runtime_error("Mesh pick coordinates must be finite.");
    const auto rotations=model_rotations(scales,radians,translation);
    auto& e=engine();std::lock_guard lock(e.mutex);const auto& canvas=e.get(dst);const auto& mesh=e.get_mesh(id);
    const auto ray=mesh_pick_ray(canvas,screen);if(!ray)return std::nullopt;
    return pick_mesh3_locked(e,canvas,mesh,*ray,scales,rotations,translation,transformed_mesh_bounds(canvas,mesh,scales,rotations,translation),canvas.view.far_plane);
}
std::optional<MeshBatchPick3> pick_mesh3_batch(Handle dst,Handle id,Vec2 screen,std::span<const MeshInstance3> instances){
    if(!std::isfinite(screen.x)||!std::isfinite(screen.y))throw std::runtime_error("Mesh pick coordinates must be finite.");
    auto& e=engine();std::lock_guard lock(e.mutex);const auto& canvas=e.get(dst);const auto& mesh=e.get_mesh(id);
    const auto faces=std::holds_alternative<std::vector<CompactMeshFace>>(mesh.geometry)?
        std::get<std::vector<CompactMeshFace>>(mesh.geometry).size():std::get<RetainedTextureGeometry>(mesh.geometry).faces.size();
    const auto work=std::max(mesh.vertices.size(),faces);
    if(instances.size()>max_mesh_instances||(work&&instances.size()>max_mesh_instance_work/work))
        throw std::runtime_error("Retained mesh pick batch exceeds work capacity.");
    if(instances.empty())return std::nullopt;
    const auto ray=mesh_pick_ray(canvas,screen);
    Vec3 magnitude{};
    if(mesh.bounds){
        const auto& b=*mesh.bounds;
        magnitude={std::max(std::abs(b.lo.x),std::abs(b.hi.x)),std::max(std::abs(b.lo.y),std::abs(b.hi.y)),std::max(std::abs(b.lo.z),std::abs(b.hi.z))};
    }else for(const auto v:mesh.vertices)magnitude={std::max(magnitude.x,std::abs(v.x)),std::max(magnitude.y,std::abs(v.y)),std::max(magnitude.z,std::abs(v.z))};
    std::optional<MeshBatchPick3> best;
    for(std::size_t n=0;n<instances.size();++n){
        const auto& i=instances[n];const auto rotations=model_rotations(i.scale,i.radians,i.translation);
        const auto bounds=transformed_mesh_bounds(canvas,mesh,i.scale,rotations,i.translation);
        const double bound=magnitude.x*std::abs(i.scale.x)+magnitude.y*std::abs(i.scale.y)+magnitude.z*std::abs(i.scale.z)+
             std::max({std::abs(i.translation.x),std::abs(i.translation.y),std::abs(i.translation.z)});
        // Validate even a later instance whose bounds miss the ray. A
        // rejected hypothetical corner falls back to the real vertices.
        if(!bounds&&bound>1e9-1)for(auto p:mesh.vertices)(void)model_point(p,i.scale,rotations,i.translation);
        if(!ray)continue;
        const auto hit=pick_mesh3_locked(e,canvas,mesh,*ray,i.scale,rotations,i.translation,bounds,best?best->hit.depth:canvas.view.far_plane);
        if(hit&&(!best||hit->depth<best->hit.depth))best=MeshBatchPick3{n,*hit};
    }
    return best;
}
void draw_textured_mesh3(Handle dst,Handle texture_id,Handle id,Vec3 scales,Vec3 radians,Vec3 translation){
    const auto rotations=model_rotations(scales,radians,translation);
    auto& e=engine();std::lock_guard lock(e.mutex);
    auto& canvas=e.get(dst);const auto& texture=e.get(texture_id);const auto& mesh=e.get_mesh(id);
    if(dst==texture_id)throw std::runtime_error("Texture and destination must be distinct canvases.");
    const auto* textured=std::get_if<RetainedTextureGeometry>(&mesh.geometry);
    if(!textured)throw std::runtime_error("Textured mesh draw requires a textured retained mesh.");
    if(const auto bounds=transformed_mesh_bounds(canvas,mesh,scales,rotations,translation);bounds&&bounds_outside_view(canvas,*bounds)){
        canvas.mark_external();return;
    }
    const auto& scratch=prepare_mesh_view(e,canvas,mesh,scales,rotations,translation);
    canvas.mark_external();
    for(const auto& f:textured->faces)
        draw_triangle_view(canvas,{scratch[f.indices[0]],textured->uvs[f.uv_indices[0]]},
                           {scratch[f.indices[1]],textured->uvs[f.uv_indices[1]]},
                           {scratch[f.indices[2]],textured->uvs[f.uv_indices[2]]},f.tint,&texture);
}
void draw_textured_mesh3_lit(Handle dst,Handle texture_id,Handle id,Vec3 scales,Vec3 radians,Vec3 translation,Vec3 direction,double ambient){
    const auto l=checked_light(direction,ambient);
    if(ambient==1){draw_textured_mesh3(dst,texture_id,id,scales,radians,translation);return;}
    const auto rotations=model_rotations(scales,radians,translation);
    auto& e=engine();std::lock_guard lock(e.mutex);
    auto& canvas=e.get(dst);const auto& texture=e.get(texture_id);const auto& mesh=e.get_mesh(id);
    if(dst==texture_id)throw std::runtime_error("Texture and destination must be distinct canvases.");
    const auto* textured=std::get_if<RetainedTextureGeometry>(&mesh.geometry);
    if(!textured)throw std::runtime_error("Textured mesh draw requires a textured retained mesh.");
    if(const auto bounds=transformed_mesh_bounds(canvas,mesh,scales,rotations,translation);bounds&&bounds_outside_view(canvas,*bounds)){
        canvas.mark_external();return;
    }
    const auto& scratch=prepare_mesh_view(e,canvas,mesh,scales,rotations,translation);
    const auto view_light=light_in_view(canvas.view,l);canvas.mark_external();
    for(const auto& f:textured->faces){
        const auto a=scratch[f.indices[0]],b=scratch[f.indices[1]],c=scratch[f.indices[2]];
        draw_triangle_view(canvas,{a,textured->uvs[f.uv_indices[0]]},{b,textured->uvs[f.uv_indices[1]]},
                           {c,textured->uvs[f.uv_indices[2]]},shade_face(a,b,c,view_light,ambient,f.tint),&texture);
    }
}
namespace {
struct MeshInstancePlan3 {
    std::array<PlaneRotation,3> rotations;
    bool culled;
};
template<class Geometry,class Draw,class Prepare>
void draw_mesh_instances_prepared(Engine& e,Canvas& canvas,const RetainedMesh3& mesh,const Geometry& faces,
                         std::span<const MeshInstance3> instances,Draw draw,Prepare prepare,bool smooth){
    const auto work=std::max(mesh.vertices.size(),faces.size());
    if(instances.size()>max_mesh_instances||(work&&instances.size()>max_mesh_instance_work/work))
        throw std::runtime_error("Retained mesh instance batch exceeds work capacity.");
    if(instances.empty())return;
    // Establish a cheap conservative coordinate proof for ordinary transforms
    // without transforming every vertex twice. Near the validated world
    // boundary, fall back to exact validation of actual vertices.
    Vec3 magnitude{};
    if(mesh.bounds){
        const auto& b=*mesh.bounds;
        magnitude={std::max(std::abs(b.lo.x),std::abs(b.hi.x)),std::max(std::abs(b.lo.y),std::abs(b.hi.y)),std::max(std::abs(b.lo.z),std::abs(b.hi.z))};
    }else for(const auto v:mesh.vertices)
        magnitude={std::max(magnitude.x,std::abs(v.x)),std::max(magnitude.y,std::abs(v.y)),std::max(magnitude.z,std::abs(v.z))};
    std::vector<MeshInstancePlan3> plan;
    plan.reserve(instances.size());
    bool visible=false;
    for(const auto& i:instances){
        auto rotations=model_rotations(i.scale,i.radians,i.translation);
        const auto bounds=transformed_mesh_bounds(canvas,mesh,i.scale,rotations,i.translation);
        const bool culled=bounds&&bounds_outside_view(canvas,*bounds);
        const double bound=magnitude.x*std::abs(i.scale.x)+magnitude.y*std::abs(i.scale.y)+magnitude.z*std::abs(i.scale.z)+
             std::max({std::abs(i.translation.x),std::abs(i.translation.y),std::abs(i.translation.z)});
        if(!bounds&&bound>1e9-1)
            for(const auto v:mesh.vertices)(void)model_point(v,i.scale,rotations,i.translation);
        plan.push_back({rotations,culled});
        visible|=!culled;
    }
    // Any allocation needed by vertex preparation happens before mutation.
    if(visible&&e.mesh_view_scratch.capacity()<mesh.vertices.size())e.mesh_view_scratch.reserve(mesh.vertices.size());
    if(visible&&smooth&&e.mesh_smooth_scratch.capacity()<mesh.vertices.size())e.mesh_smooth_scratch.reserve(mesh.vertices.size());
    canvas.mark_external();
    for(std::size_t index=0;index<instances.size();++index){
        const auto& p=plan[index];if(p.culled)continue;
        const auto& i=instances[index];
        const auto& points=prepare_mesh_view(e,canvas,mesh,i.scale,p.rotations,i.translation);
        prepare(points);
        for(const auto& f:faces)draw(points,f);
    }
}
template<class Geometry,class Draw>
void draw_mesh_instances(Engine& e,Canvas& canvas,const RetainedMesh3& mesh,const Geometry& faces,
                         std::span<const MeshInstance3> instances,Draw draw){
    draw_mesh_instances_prepared(e,canvas,mesh,faces,instances,draw,[](const auto&){},false);
}
}
void draw_mesh3_batch(Handle dst,Handle id,std::span<const MeshInstance3> instances){
    auto& e=engine();std::lock_guard lock(e.mutex);auto& canvas=e.get(dst);const auto& mesh=e.get_mesh(id);
    const auto* faces=std::get_if<std::vector<CompactMeshFace>>(&mesh.geometry);
    if(!faces)throw std::runtime_error("Colored mesh draw requires a colored retained mesh.");
    draw_mesh_instances(e,canvas,mesh,*faces,instances,[&](const auto& points,const auto& f){
        draw_triangle_view(canvas,{points[f.indices[0]]},{points[f.indices[1]]},{points[f.indices[2]]},f.color);
    });
}
void draw_textured_mesh3_batch(Handle dst,Handle texture_id,Handle id,std::span<const MeshInstance3> instances){
    auto& e=engine();std::lock_guard lock(e.mutex);auto& canvas=e.get(dst);const auto& texture=e.get(texture_id);const auto& mesh=e.get_mesh(id);
    if(dst==texture_id)throw std::runtime_error("Texture and destination must be distinct canvases.");
    const auto* textured=std::get_if<RetainedTextureGeometry>(&mesh.geometry);
    if(!textured)throw std::runtime_error("Textured mesh draw requires a textured retained mesh.");
    draw_mesh_instances(e,canvas,mesh,textured->faces,instances,[&](const auto& points,const auto& f){
        draw_triangle_view(canvas,{points[f.indices[0]],textured->uvs[f.uv_indices[0]]},
                           {points[f.indices[1]],textured->uvs[f.uv_indices[1]]},
                           {points[f.indices[2]],textured->uvs[f.uv_indices[2]]},f.tint,&texture);
    });
}
void draw_mesh3_batch_wireframe(Handle dst,Handle id,std::span<const MeshInstance3> instances,Color color){
    auto& e=engine();std::lock_guard lock(e.mutex);auto& canvas=e.get(dst);const auto& mesh=e.get_mesh(id);
    const auto draw=[&](const auto& points,const auto& f){
        const auto a=points[f.indices[0]],b=points[f.indices[1]],c=points[f.indices[2]];
        draw_line_view(canvas,a,b,color);draw_line_view(canvas,b,c,color);draw_line_view(canvas,c,a,color);
    };
    if(const auto* faces=std::get_if<std::vector<CompactMeshFace>>(&mesh.geometry))
        draw_mesh_instances(e,canvas,mesh,*faces,instances,draw);
    else
        draw_mesh_instances(e,canvas,mesh,std::get<RetainedTextureGeometry>(mesh.geometry).faces,instances,draw);
}
void draw_mesh3_wireframe(Handle dst,Handle id,Vec3 scale,Vec3 radians,Vec3 translation,Color color){
    const MeshInstance3 i{scale,radians,translation};draw_mesh3_batch_wireframe(dst,id,std::span<const MeshInstance3>(&i,1),color);
}
void draw_mesh3_batch_lit(Handle dst,Handle id,std::span<const MeshInstance3> instances,Vec3 direction,double ambient){
    const auto light=checked_light(direction,ambient);
    if(ambient==1){draw_mesh3_batch(dst,id,instances);return;}
    auto& e=engine();std::lock_guard lock(e.mutex);auto& canvas=e.get(dst);const auto& mesh=e.get_mesh(id);
    const auto* faces=std::get_if<std::vector<CompactMeshFace>>(&mesh.geometry);
    if(!faces)throw std::runtime_error("Colored mesh draw requires a colored retained mesh.");
    const auto view_light=light_in_view(canvas.view,light);
    draw_mesh_instances(e,canvas,mesh,*faces,instances,[&](const auto& points,const auto& f){
        const auto a=points[f.indices[0]],b=points[f.indices[1]],c=points[f.indices[2]];
        draw_triangle_view(canvas,{a},{b},{c},shade_face(a,b,c,view_light,ambient,f.color));
    });
}
void draw_mesh3_batch_smooth_lit(Handle dst,Handle id,std::span<const MeshInstance3> instances,Vec3 direction,double ambient){
    const auto light=checked_light(direction,ambient);
    if(ambient==1){draw_mesh3_batch(dst,id,instances);return;}
    auto& e=engine();std::lock_guard lock(e.mutex);auto& canvas=e.get(dst);const auto& mesh=e.get_mesh(id);
    const auto* faces=std::get_if<std::vector<CompactMeshFace>>(&mesh.geometry);
    if(!faces)throw std::runtime_error("Smooth lighting requires a colored retained mesh.");
    const auto view_light=light_in_view(canvas.view,light);
    draw_mesh_instances_prepared(e,canvas,mesh,*faces,instances,
        [&](const auto& points,const auto& f){render_smooth_face(canvas,points,e.mesh_smooth_scratch,f);},
        [&](const auto& points){prepare_smooth_normals(e,points,*faces,view_light,ambient);},true);
}
void draw_textured_mesh3_batch_lit(Handle dst,Handle texture_id,Handle id,std::span<const MeshInstance3> instances,Vec3 direction,double ambient){
    const auto light=checked_light(direction,ambient);
    if(ambient==1){draw_textured_mesh3_batch(dst,texture_id,id,instances);return;}
    auto& e=engine();std::lock_guard lock(e.mutex);auto& canvas=e.get(dst);const auto& texture=e.get(texture_id);const auto& mesh=e.get_mesh(id);
    if(dst==texture_id)throw std::runtime_error("Texture and destination must be distinct canvases.");
    const auto* textured=std::get_if<RetainedTextureGeometry>(&mesh.geometry);
    if(!textured)throw std::runtime_error("Textured mesh draw requires a textured retained mesh.");
    const auto view_light=light_in_view(canvas.view,light);
    draw_mesh_instances(e,canvas,mesh,textured->faces,instances,[&](const auto& points,const auto& f){
        const auto a=points[f.indices[0]],b=points[f.indices[1]],c=points[f.indices[2]];
        draw_triangle_view(canvas,{a,textured->uvs[f.uv_indices[0]]},{b,textured->uvs[f.uv_indices[1]]},
                           {c,textured->uvs[f.uv_indices[2]]},shade_face(a,b,c,view_light,ambient,f.tint),&texture);
    });
}
namespace {
std::array<PlaneRotation,6> model4_rotations(Vec4 scales,const std::array<double,6>& radians,Vec4 translation){
    validate(scales);validate(translation);
    return {plane_rotation(0,1,radians[0]),plane_rotation(0,2,radians[1]),plane_rotation(0,3,radians[2]),
            plane_rotation(1,2,radians[3]),plane_rotation(1,3,radians[4]),plane_rotation(2,3,radians[5])};
}
Vec4 model4_point(Vec4 point,Vec4 scales,const std::array<PlaneRotation,6>& rotations,Vec4 translation){
    std::array<double,4> v{point.x*scales.x,point.y*scales.y,point.z*scales.z,point.w*scales.w};
    for(const auto& rotation:rotations)rotation.apply(v);
    const Vec4 transformed{v[0]+translation.x,v[1]+translation.y,v[2]+translation.z,v[3]+translation.w};
    validate(transformed);return transformed;
}
}
std::vector<Vec4> transform4(std::span<const Vec4> vertices,Vec4 scales,
                            const std::array<double,6>& radians,Vec4 translation) {
    if(vertices.size()>max_mesh_vertices)throw std::runtime_error("Transform exceeds vertex capacity.");
    const auto rotations=model4_rotations(scales,radians,translation);
    std::vector<Vec4> output;
    output.reserve(vertices.size());
    for(auto point:vertices){
        validate(point);
        output.push_back(model4_point(point,scales,rotations,translation));
    }
    return output;
}
Handle create_mesh4(std::vector<Vec4> vertices,std::vector<MeshFace> faces){
    validate_mesh(std::span<const Vec4>(vertices),std::span<const MeshFace>(faces));
    limit_vertex_capacity(vertices);
    RetainedMesh4 mesh;mesh.vertices=std::move(vertices);mesh.prepare_bounds(faces.size());mesh.faces.reserve(faces.size());
    for(const auto& f:faces)mesh.faces.push_back({compact_indices(f.indices),f.color});
    return store_mesh(std::move(mesh));
}
void close_mesh4(Handle id){
    auto& e=engine();std::lock_guard lock(e.mutex);
    const auto& mesh=e.get_mesh4(id);e.mesh_bytes-=mesh.bytes();e.meshes4.erase(id);
    if(e.meshes4.empty()){
        std::vector<Vec4>().swap(e.mesh4_scratch);
        std::vector<MeshPick4Homogeneous>().swap(e.mesh4_pick_scratch);
    }
}
Mesh4Stats mesh4_stats(Handle id){
    auto& e=engine();std::lock_guard lock(e.mutex);const auto& mesh=e.get_mesh4(id);
    return {mesh.vertices.size(),mesh.faces.size(),mesh.bytes()};
}
namespace {
// Conservative object-level rejection. The 4D affine model maps a local
// hyperrectangle into a convex hull of its sixteen transformed corners.
// If all corners are beyond the W plane, no face survives. Otherwise,
// only use the projected frustum proof when every corner has a positive,
// well-conditioned projection denominator. Each homogeneous 3D plane
// numerator is affine in the transformed 4D point, so a strict negative
// bound at all corners proves no triangle can enter that plane.
bool mesh4_outside_view(const Canvas& canvas,const RetainedMesh4& mesh,Vec4 scales,
                        const std::array<PlaneRotation,6>& rotations,Vec4 translation,
                        double distance,double max_w){
    if(!mesh.bounds)return false;
    const auto& local=*mesh.bounds;
    std::array<Vec4,16> corners{};
    double min_w=1e9,max_corner_w=-1e9;
    try{
        for(unsigned i=0;i<corners.size();++i){
            const Vec4 p{i&1?local.hi.x:local.lo.x,i&2?local.hi.y:local.lo.y,
                         i&4?local.hi.z:local.lo.z,i&8?local.hi.w:local.lo.w};
            const auto world=model4_point(p,scales,rotations,translation);
            // Reject the optimization, not the draw, near world validation
            // limits or for hypothetical corners outside the valid domain.
            if(std::max({std::abs(world.x),std::abs(world.y),std::abs(world.z),std::abs(world.w)})>1e9-1)return false;
            corners[i]=world;min_w=std::min(min_w,world.w);max_corner_w=std::max(max_corner_w,world.w);
        }
    }catch(const std::runtime_error&){return false;}
    // Absolute world-space slack avoids false rejection due to transform
    // cancellation. Near W or a crossing always falls back to clipping.
    constexpr double w_slack=1e-4;
    if(min_w>max_w+w_slack)return true;
    if(max_corner_w>max_w-w_slack)return false;
    std::array<bool,6> outside{true,true,true,true,true,true};
    const auto& view=canvas.view;const long double aspect=static_cast<long double>(canvas.width)/canvas.height;
    const long double plane_factor=std::max({1.L,static_cast<long double>(view.tan_y)*aspect,static_cast<long double>(view.tan_y),aspect,
        static_cast<long double>(view.ortho_half_height)*aspect,static_cast<long double>(view.ortho_half_height),
        std::abs(static_cast<long double>(view.eye.x)),std::abs(static_cast<long double>(view.eye.y)),std::abs(static_cast<long double>(view.eye.z)),
        static_cast<long double>(view.far_plane),static_cast<long double>(distance)});
    for(const auto p:corners){
        const long double q=static_cast<long double>(distance)-p.w;
        if(q<=0)return false;
        const long double factor=distance;
        const long double x=factor*p.x-q*view.eye.x,
                          y=factor*p.y-q*view.eye.y,
                          z=factor*p.z-q*view.eye.z;
        const auto dot_h=[&](Vec3 v){return x*v.x+y*v.y+z*v.z;};
        const long double vx=dot_h(view.right),vy=dot_h(view.up),vz=dot_h(view.forward);
        const long double hy=view.ortho_half_height>0?q*view.ortho_half_height:vz*view.tan_y;
        const long double hx=hy*aspect;
        const std::array<long double,6> numerator{vz-q*view.near_plane,q*view.far_plane-vz,hx+vx,hx-vx,hy+vy,hy-vy};
        // Include both raw terms before cancellation and a world error
        // allowance. The conservative margin intentionally loses culling
        // near grazing faces, short distances and extreme coordinates.
        const long double raw=std::max({1.L,std::abs(factor*p.x),std::abs(factor*p.y),std::abs(factor*p.z),
            std::abs(q*view.eye.x),std::abs(q*view.eye.y),std::abs(q*view.eye.z),
            std::abs(q*view.near_plane),std::abs(q*view.far_plane),std::abs(hx),std::abs(hy)});
        const long double margin=raw*1e-8L+w_slack*plane_factor*16.L;
        bool any=false;
        for(std::size_t i=0;i<outside.size();++i){outside[i]=outside[i]&&numerator[i]<-margin;any|=outside[i];}
        if(!any)return false;
    }
    return std::any_of(outside.begin(),outside.end(),[](bool v){return v;});
}
bool prepare_mesh4(Engine& e,const RetainedMesh4& mesh,Vec4 scales,const std::array<PlaneRotation,6>& rotations,Vec4 translation,double max_w){
    auto& scratch=e.mesh4_scratch;scratch.resize(mesh.vertices.size());
    // Sparse meshes may have very many unused vertices. Only do the cached
    // projection pass if there are enough faces to amortize it.
    bool cache_view=mesh.faces.size()>=mesh.vertices.size();
    for(std::size_t i=0;i<mesh.vertices.size();++i){
        scratch[i]=model4_point(mesh.vertices[i],scales,rotations,translation);
        if(cache_view && scratch[i].w>max_w)cache_view=false;
    }
    return cache_view;
}
void render_mesh4(Canvas& canvas,const RetainedMesh4& mesh,std::vector<Vec4>& scratch,double distance,double max_w,bool cache_view){
    if(cache_view){
        // Every vertex lies inside the 4D near plane. Overwrite the same
        // scratch xyz with the exact 4D projection and 3D view transform.
        // The near-W clipping path below needs original world coordinates,
        // so never enter this path if any vertex crosses that plane.
        for(auto& point:scratch){
            const auto view=view_space(canvas.view,project4_unchecked(point,distance));
            point.x=view.x;point.y=view.y;point.z=view.z;
        }
        const auto vertex=[&scratch](std::size_t index){
            const auto& p=scratch[index];return Vertex{{p.x,p.y,p.z}};
        };
        for(const auto& f:mesh.faces)
            draw_triangle_view(canvas,vertex(f.indices[0]),vertex(f.indices[1]),vertex(f.indices[2]),f.color);
    }else{
        for(const auto& f:mesh.faces)
            draw_triangle4(canvas,scratch[f.indices[0]],scratch[f.indices[1]],scratch[f.indices[2]],distance,max_w,f.color);
    }
}
}
void draw_mesh4(Handle destination,Handle id,Vec4 scales,const std::array<double,6>& radians,Vec4 translation,double distance){
    const double max_w=distance-near4(distance);const auto rotations=model4_rotations(scales,radians,translation);
    auto& e=engine();std::lock_guard lock(e.mutex);auto& canvas=e.get(destination);const auto& mesh=e.get_mesh4(id);
    if(mesh4_outside_view(canvas,mesh,scales,rotations,translation,distance,max_w)){canvas.mark_external();return;}
    const bool cached=prepare_mesh4(e,mesh,scales,rotations,translation,max_w);canvas.mark_external();
    render_mesh4(canvas,mesh,e.mesh4_scratch,distance,max_w,cached);
}
namespace {
std::optional<MeshPick4> pick_mesh4_locked(Engine& e,const Canvas& canvas,const RetainedMesh4& mesh,
          const MeshPickRay3& ray,Vec4 scales,const std::array<PlaneRotation,6>& rotations,Vec4 translation,
          double distance,double max_w,double max_depth){
    if(mesh4_outside_view(canvas,mesh,scales,rotations,translation,distance,max_w))return std::nullopt;
    // Retain original transformed 4D points for perspective recovery;
    // reuse ordinary mesh scratch instead of allocating projected copies.
    (void)prepare_mesh4(e,mesh,scales,rotations,translation,max_w);
    const auto& points=e.mesh4_scratch;const auto& view=canvas.view;
    const auto origin=ray.origin,direction=ray.direction;
    constexpr long double epsilon=32*std::numeric_limits<double>::epsilon();
    // Solve the camera ray equations in homogeneous 4D projection
    // coordinates. This avoids huge projected fan vertices when a face
    // crosses the W near plane and keeps original barycentric weights.
    const auto homogeneous=[&](Vec4 p){
        const long double d=static_cast<long double>(distance)-p.w;
        const long double x=static_cast<long double>(distance)*p.x-d*view.eye.x,
                          y=static_cast<long double>(distance)*p.y-d*view.eye.y,
                          z=static_cast<long double>(distance)*p.z-d*view.eye.z;
        const auto dot_h=[&](Vec3 v){return x*v.x+y*v.y+z*v.z;};
        const long double vz=dot_h(view.forward);
        return MeshPick4Homogeneous{dot_h(view.right)-d*origin.x-vz*direction.x,
                                    dot_h(view.up)-d*origin.y-vz*direction.y,vz,d};
    };
    // A dense mesh reuses vertex ray-plane terms across adjacent faces.
    // Keep the original world scratch intact for exact barycentric recovery.
    // Sparse and very small assets do not allocate the extra cache.
    const bool cache=points.size()>=64&&mesh.faces.size()>=points.size()+points.size()/2;
    auto& terms=e.mesh4_pick_scratch;
    if(cache){
        terms.resize(points.size());
        for(std::size_t i=0;i<points.size();++i)terms[i]=homogeneous(points[i]);
    }
    const auto term=[&](std::size_t index){return cache?terms[index]:homogeneous(points[index]);};
    std::optional<MeshPick4> best;
    for(std::size_t face=0;face<mesh.faces.size();++face){
        const auto& f=mesh.faces[face];
        const std::array<Vec4,3> input{points[f.indices[0]],points[f.indices[1]],points[f.indices[2]]};
        if(input[0].w>max_w&&input[1].w>max_w&&input[2].w>max_w)continue;
        const auto h0=term(f.indices[0]),h1=term(f.indices[1]),h2=term(f.indices[2]);
        const long double u1=h1.u-h0.u,u2=h2.u-h0.u,v1=h1.v-h0.v,v2=h2.v-h0.v;
        const long double det=u1*v2-u2*v1;
        if(!std::isfinite(det)||std::abs(det)<=epsilon*std::hypot(u1,v1)*std::hypot(u2,v2))continue;
        long double b=(-h0.u*v2+h0.v*u2)/det,c=(h0.u*v1-h0.v*u1)/det;
        if(!std::isfinite(b)||!std::isfinite(c)||b< -epsilon||c< -epsilon||b+c>1+epsilon)continue;
        b=std::clamp(b,0.L,1.L);c=std::clamp(c,0.L,1.L-b);
        const long double a=1-b-c;
        const auto blend=[&](auto member){return a*(input[0].*member)+b*(input[1].*member)+c*(input[2].*member);};
        const long double w=blend(&Vec4::w);
        // Near-W clipping is a half-space in the original triangle.
        // All positive-depth camera tests happen after that condition.
        if(w>max_w)continue;
        const long double denominator=a*h0.denominator+b*h1.denominator+c*h2.denominator;
        if(denominator<=0||!std::isfinite(denominator))continue;
        const long double view_z=(a*h0.z+b*h1.z+c*h2.z)/denominator;
        if(!std::isfinite(view_z)||view_z<view.near_plane||view_z>max_depth)continue;
        const double depth=static_cast<double>(view_z);
        if(best&&depth>=best->depth)continue;
        const Vec4 world{static_cast<double>(blend(&Vec4::x)),static_cast<double>(blend(&Vec4::y)),
                         static_cast<double>(blend(&Vec4::z)),static_cast<double>(w)};
        const auto local=plus(origin,scale(direction,depth));
        const auto projected_world=plus(view.eye,plus(scale(view.right,local.x),plus(scale(view.up,local.y),scale(view.forward,local.z))));
        best=MeshPick4{face,depth,world,projected_world,{static_cast<double>(a),static_cast<double>(b),static_cast<double>(c)}};
    }
    return best;
}
}
std::optional<MeshPick4> pick_mesh4(Handle dst,Handle id,Vec2 screen,Vec4 scales,
          const std::array<double,6>& radians,Vec4 translation,double distance){
    if(!std::isfinite(screen.x)||!std::isfinite(screen.y))throw std::runtime_error("4D mesh pick coordinates must be finite.");
    const double max_w=distance-near4(distance);const auto rotations=model4_rotations(scales,radians,translation);
    auto& e=engine();std::lock_guard lock(e.mutex);const auto& canvas=e.get(dst);const auto& mesh=e.get_mesh4(id);
    const auto ray=mesh_pick_ray(canvas,screen);if(!ray)return std::nullopt;
    return pick_mesh4_locked(e,canvas,mesh,*ray,scales,rotations,translation,distance,max_w,canvas.view.far_plane);
}
std::optional<MeshBatchPick4> pick_mesh4_batch(Handle dst,Handle id,Vec2 screen,std::span<const MeshInstance4> instances,double distance){
    if(!std::isfinite(screen.x)||!std::isfinite(screen.y))throw std::runtime_error("4D mesh pick coordinates must be finite.");
    const double max_w=distance-near4(distance);
    auto& e=engine();std::lock_guard lock(e.mutex);const auto& canvas=e.get(dst);const auto& mesh=e.get_mesh4(id);
    const auto work=std::max(mesh.vertices.size(),mesh.faces.size());
    if(instances.size()>max_mesh_instances||(work&&instances.size()>max_mesh_instance_work/work))
        throw std::runtime_error("Retained 4D mesh pick batch exceeds work capacity.");
    if(instances.empty())return std::nullopt;
    const auto ray=mesh_pick_ray(canvas,screen);
    Vec4 magnitude{};
    if(mesh.bounds){
        const auto& b=*mesh.bounds;
        magnitude={std::max(std::abs(b.lo.x),std::abs(b.hi.x)),std::max(std::abs(b.lo.y),std::abs(b.hi.y)),
                   std::max(std::abs(b.lo.z),std::abs(b.hi.z)),std::max(std::abs(b.lo.w),std::abs(b.hi.w))};
    }else for(auto p:mesh.vertices)magnitude={std::max(magnitude.x,std::abs(p.x)),std::max(magnitude.y,std::abs(p.y)),std::max(magnitude.z,std::abs(p.z)),std::max(magnitude.w,std::abs(p.w))};
    std::optional<MeshBatchPick4> best;
    for(std::size_t n=0;n<instances.size();++n){
        const auto& i=instances[n];const auto rotations=model4_rotations(i.scale,i.radians,i.translation);
        const double bound=magnitude.x*std::abs(i.scale.x)+magnitude.y*std::abs(i.scale.y)+magnitude.z*std::abs(i.scale.z)+magnitude.w*std::abs(i.scale.w)+
            std::max({std::abs(i.translation.x),std::abs(i.translation.y),std::abs(i.translation.z),std::abs(i.translation.w)});
        // Validate potentially out-of-range transformed vertices even
        // if the pointer is offscreen or an earlier instance wins.
        if(bound>1e9-1)for(auto p:mesh.vertices)(void)model4_point(p,i.scale,rotations,i.translation);
        if(!ray)continue;
        const auto hit=pick_mesh4_locked(e,canvas,mesh,*ray,i.scale,rotations,i.translation,distance,max_w,best?best->hit.depth:canvas.view.far_plane);
        if(hit&&(!best||hit->depth<best->hit.depth))best=MeshBatchPick4{n,*hit};
    }
    return best;
}
namespace {
template<class Render>
void draw_mesh4_instances(Engine& e,Canvas& canvas,const RetainedMesh4& mesh,std::span<const MeshInstance4> instances,double distance,double max_w,Render render){
    const auto work=std::max(mesh.vertices.size(),mesh.faces.size());
    if(instances.size()>max_mesh_instances||(work&&instances.size()>max_mesh_instance_work/work))
        throw std::runtime_error("Retained 4D mesh instance batch exceeds work capacity.");
    if(instances.empty())return;
    Vec4 magnitude{};
    if(mesh.bounds){
        const auto& b=*mesh.bounds;
        magnitude={std::max(std::abs(b.lo.x),std::abs(b.hi.x)),std::max(std::abs(b.lo.y),std::abs(b.hi.y)),
                   std::max(std::abs(b.lo.z),std::abs(b.hi.z)),std::max(std::abs(b.lo.w),std::abs(b.hi.w))};
    }else for(auto p:mesh.vertices)magnitude={std::max(magnitude.x,std::abs(p.x)),std::max(magnitude.y,std::abs(p.y)),std::max(magnitude.z,std::abs(p.z)),std::max(magnitude.w,std::abs(p.w))};
    struct Plan {std::array<PlaneRotation,6> rotations;bool culled;};
    std::vector<Plan> plan;plan.reserve(instances.size());bool visible=false;
    for(const auto& i:instances){
        auto rotations=model4_rotations(i.scale,i.radians,i.translation);
        const double bound=magnitude.x*std::abs(i.scale.x)+magnitude.y*std::abs(i.scale.y)+magnitude.z*std::abs(i.scale.z)+magnitude.w*std::abs(i.scale.w)+
            std::max({std::abs(i.translation.x),std::abs(i.translation.y),std::abs(i.translation.z),std::abs(i.translation.w)});
        const bool culled=mesh4_outside_view(canvas,mesh,i.scale,rotations,i.translation,distance,max_w);
        if(!culled&&bound>1e9-1)for(auto p:mesh.vertices)(void)model4_point(p,i.scale,rotations,i.translation);
        plan.push_back({rotations,culled});visible|=!culled;
    }
    if(visible&&e.mesh4_scratch.capacity()<mesh.vertices.size())e.mesh4_scratch.reserve(mesh.vertices.size());
    canvas.mark_external();
    for(std::size_t n=0;n<instances.size();++n){
        if(plan[n].culled)continue;
        const auto& i=instances[n];const bool cached=prepare_mesh4(e,mesh,i.scale,plan[n].rotations,i.translation,max_w);
        render(e.mesh4_scratch,cached);
    }
}
void render_mesh4_wireframe(Canvas& canvas,const RetainedMesh4& mesh,std::vector<Vec4>& scratch,double distance,double max_w,bool cached,Color color){
    if(cached){
        for(auto& p:scratch){const auto v=view_space(canvas.view,project4_unchecked(p,distance));p.x=v.x;p.y=v.y;p.z=v.z;}
        const auto point=[&](std::size_t idx){const auto& p=scratch[idx];return Vec3{p.x,p.y,p.z};};
        for(const auto& f:mesh.faces){
            const auto a=point(f.indices[0]),b=point(f.indices[1]),c=point(f.indices[2]);
            draw_line_view(canvas,a,b,color);draw_line_view(canvas,b,c,color);draw_line_view(canvas,c,a,color);
        }
    }else for(const auto& f:mesh.faces){
        const auto a=scratch[f.indices[0]],b=scratch[f.indices[1]],c=scratch[f.indices[2]];
        draw_line4(canvas,a,b,distance,max_w,color);draw_line4(canvas,b,c,distance,max_w,color);draw_line4(canvas,c,a,distance,max_w,color);
    }
}
void render_mesh4_lit(Canvas& canvas,const RetainedMesh4& mesh,std::vector<Vec4>& scratch,double distance,double max_w,bool cache_view,Vec3 view_light,double ambient){
    const auto draw_lit=[&](Vec3 a,Vec3 b,Vec3 c,Color color){
        draw_triangle_view(canvas,{a},{b},{c},shade_face(a,b,c,view_light,ambient,color));
    };
    const auto project_view=[&](Vec4 p){return view_space(canvas.view,project4_unchecked(p,distance));};
    if(cache_view){
        for(auto& point:scratch){const auto p=project_view(point);point.x=p.x;point.y=p.y;point.z=p.z;}
        const auto point=[&](std::size_t index){auto p=scratch[index];return Vec3{p.x,p.y,p.z};};
        for(const auto& f:mesh.faces)draw_lit(point(f.indices[0]),point(f.indices[1]),point(f.indices[2]),f.color);
    }else{
        // A face can cross the 4D near plane. Clip before projecting or
        // shading; a fan of at most two projected triangles follows the
        // same winding and shared 3D depth path as an unlit 4D face.
        for(const auto& f:mesh.faces){
            const std::array<Vec4,3> input{scratch[f.indices[0]],scratch[f.indices[1]],scratch[f.indices[2]]};
            std::array<Vec4,4> polygon{};std::size_t count=0;
            auto prev=input.back();bool prev_inside=prev.w<=max_w;
            for(auto cur:input){const bool inside=cur.w<=max_w;
                if(inside!=prev_inside)polygon[count++]=intersect4(prev,cur,max_w);
                if(inside)polygon[count++]=cur;
                prev=cur;prev_inside=inside;
            }
            if(count<3)continue;
            const auto first=project_view(polygon[0]);
            auto prior=project_view(polygon[1]);
            for(std::size_t i=2;i<count;++i){const auto next=project_view(polygon[i]);draw_lit(first,prior,next,f.color);prior=next;}
        }
    }
}

}
void draw_mesh4_batch(Handle destination,Handle id,std::span<const MeshInstance4> instances,double distance){
    const double max_w=distance-near4(distance);
    auto& e=engine();std::lock_guard lock(e.mutex);auto& canvas=e.get(destination);const auto& mesh=e.get_mesh4(id);
    draw_mesh4_instances(e,canvas,mesh,instances,distance,max_w,[&](auto& scratch,bool cached){
        render_mesh4(canvas,mesh,scratch,distance,max_w,cached);
    });
}
void draw_mesh4_batch_wireframe(Handle destination,Handle id,std::span<const MeshInstance4> instances,double distance,Color color){
    const double max_w=distance-near4(distance);
    auto& e=engine();std::lock_guard lock(e.mutex);auto& canvas=e.get(destination);const auto& mesh=e.get_mesh4(id);
    draw_mesh4_instances(e,canvas,mesh,instances,distance,max_w,[&](auto& scratch,bool cached){
        render_mesh4_wireframe(canvas,mesh,scratch,distance,max_w,cached,color);
    });
}
void draw_mesh4_wireframe(Handle destination,Handle id,Vec4 scale,const std::array<double,6>& radians,Vec4 translation,double distance,Color color){
    const MeshInstance4 i{scale,radians,translation};draw_mesh4_batch_wireframe(destination,id,std::span<const MeshInstance4>(&i,1),distance,color);
}
void draw_mesh4_batch_lit(Handle destination,Handle id,std::span<const MeshInstance4> instances,double distance,Vec3 direction,double ambient){
    const auto light=checked_light(direction,ambient);
    if(ambient==1){draw_mesh4_batch(destination,id,instances,distance);return;}
    const double max_w=distance-near4(distance);
    auto& e=engine();std::lock_guard lock(e.mutex);auto& canvas=e.get(destination);const auto& mesh=e.get_mesh4(id);
    const auto view_light=light_in_view(canvas.view,light);
    draw_mesh4_instances(e,canvas,mesh,instances,distance,max_w,[&](auto& scratch,bool cached){
        render_mesh4_lit(canvas,mesh,scratch,distance,max_w,cached,view_light,ambient);
    });
}
void draw_mesh4_lit(Handle destination,Handle id,Vec4 scales,const std::array<double,6>& radians,
                    Vec4 translation,double distance,Vec3 direction,double ambient){
    const auto light=checked_light(direction,ambient);
    if(ambient==1){draw_mesh4(destination,id,scales,radians,translation,distance);return;}
    const double max_w=distance-near4(distance);
    const auto rotations=model4_rotations(scales,radians,translation);
    auto& e=engine();std::lock_guard lock(e.mutex);
    auto& canvas=e.get(destination);const auto& mesh=e.get_mesh4(id);
    if(mesh4_outside_view(canvas,mesh,scales,rotations,translation,distance,max_w)){canvas.mark_external();return;}
    const auto cached=prepare_mesh4(e,mesh,scales,rotations,translation,max_w);
    const auto view_light=light_in_view(canvas.view,light);canvas.mark_external();
    render_mesh4_lit(canvas,mesh,e.mesh4_scratch,distance,max_w,cached,view_light,ambient);
}
std::optional<Vec3> project4(Vec4 p,double distance) {
    validate(p);
    if(p.w>distance-near4(distance))return std::nullopt;
    return project4_unchecked(p,distance);
}
namespace {
void validate_inverse4(Vec3 projected,double w){
    if(!valid_component(w)||!std::isfinite(projected.x)||!std::isfinite(projected.y)||!std::isfinite(projected.z))
        throw std::runtime_error("Inverse 4D projection requires finite coordinates and w within +/-1e9.");
}
std::optional<Vec4> unproject4_with_clip(Vec3 projected,double w,double distance,double clip){
    if(w>clip)return std::nullopt;
    const double inverse=(distance-w)/distance;
    const Vec4 result{projected.x*inverse,projected.y*inverse,projected.z*inverse,w};
    if(!valid_component(result.x)||!valid_component(result.y)||!valid_component(result.z))return std::nullopt;
    return result;
}
}
std::optional<Vec4> unproject4(Vec3 projected,double w,double distance){
    const double clip=distance-near4(distance);validate_inverse4(projected,w);
    return unproject4_with_clip(projected,w,distance,clip);
}
std::vector<std::optional<Vec3>> project4_batch(std::span<const Vec4> points,double distance){
    const double clip=distance-near4(distance);
    if(points.size()>max_mesh_vertices)throw std::runtime_error("4D projection batch exceeds vertex capacity.");
    for(auto point:points)validate(point);
    std::vector<std::optional<Vec3>> result;result.reserve(points.size());
    for(auto point:points){
        if(point.w>clip)result.emplace_back(std::nullopt);
        else result.emplace_back(project4_unchecked(point,distance));
    }
    return result;
}
std::vector<std::optional<Vec4>> project4_screen_batch(Handle id,std::span<const Vec4> points,double distance,bool inverse){
    const double clip=distance-near4(distance);
    if(points.size()>max_camera3_points)throw std::runtime_error("4D screen batch exceeds 65536 points.");
    if(inverse){for(const auto& p:points)validate_inverse4({p.x,p.y,p.z},p.w);}
    else{for(const auto& p:points)validate(p);}
    View view;int width,height;
    {
        auto& e=engine();std::lock_guard lock(e.mutex);const auto& c=e.get(id);
        view=c.view;width=c.width;height=c.height;
    }
    std::vector<std::optional<Vec4>> result;result.reserve(points.size());
    for(const auto& p:points){
        if(p.w>clip){result.emplace_back(std::nullopt);continue;}
        if(inverse){
            const auto projected=unproject3_view(view,width,height,{p.x,p.y,p.z});
            result.push_back(projected?unproject4_with_clip(*projected,p.w,distance,clip):std::nullopt);
        }else{
            const auto projected=project4_unchecked(p,distance);
            // Match the public 3D coordinate domain. A near-singularity
            // projection outside that domain cannot round-trip through it.
            if(!valid_component(projected.x)||!valid_component(projected.y)||!valid_component(projected.z)){
                result.emplace_back(std::nullopt);continue;
            }
            const auto screen=project3_view(view,width,height,projected);
            if(screen)result.emplace_back(Vec4{screen->x,screen->y,screen->z,p.w});
            else result.emplace_back(std::nullopt);
        }
    }
    return result;
}
// Slice the affine 4D box in model-relative normalized coordinates. Each
// crossing vertex remembers its incident cubic facets; each facet yields
// one convex polygon in the three-dimensional section.
TesseractSlice tesseract_slice4(Vec4 extents,const std::array<double,6>& radians,Vec4 translation,double w){
    const auto rotations=model4_rotations(extents,radians,translation);
    if(!valid_component(w))throw std::runtime_error("Slice w must be finite and within +/-1e9.");
    const std::array<double,4> lengths{extents.x,extents.y,extents.z,extents.w};
    const double largest=*std::max_element(lengths.begin(),lengths.end());
    const double smallest=*std::min_element(lengths.begin(),lengths.end());
    if(smallest<1e-6||largest>1e9||smallest/largest<1e-6)
        throw std::runtime_error("Tesseract half extents require 1e-6..1e9 and an aspect ratio at most 1e6.");
    // A local basis gives both the normalized 4D vertices and each
    // outward facet normal. Translation must not affect intersection precision.
    std::array<std::array<double,4>,4> basis{};
    for(int axis=0;axis<4;++axis){
        basis[axis][axis]=1;
        for(const auto& r:rotations)r.apply(basis[axis]);
    }
    struct Corner {Vec3 p{};double height=0;unsigned mask=0;};
    std::array<Corner,16> corners{};
    constexpr double tol=64*std::numeric_limits<double>::epsilon();
    const double target=(w-translation.w)/largest;
    double support=0;
    for(int axis=0;axis<4;++axis)support+=std::abs(basis[axis][3])*lengths[axis]/largest;
    if(std::abs(target)>support+tol)return {};
    for(unsigned id=0;id<16;++id){
        auto& c=corners[id];c.height=-target;
        for(unsigned axis=0;axis<4;++axis){
            const bool high=(id&(1u<<axis))!=0;
            const double d=(high?1.0:-1.0)*lengths[axis]/largest;
            const auto& b=basis[axis];
            c.p=plus(c.p,{d*b[0],d*b[1],d*b[2]});c.height+=d*b[3];
            c.mask|=1u<<(2*axis+static_cast<unsigned>(high));
        }
        if(std::abs(c.height)<=tol)c.height=0;
    }
    // At most 32 edge intersections, plus exact corner hits. Each corner
    // is inserted once; endpoints of in-plane edges do not create duplicates.
    std::vector<Corner> points;points.reserve(32);
    for(const auto& c:corners)if(c.height==0)points.push_back(c);
    for(unsigned id=0;id<16;++id)for(unsigned axis=0;axis<4;++axis){
        const auto bit=1u<<axis;if(id&bit)continue;
        const auto& a=corners[id];const auto& b=corners[id|bit];
        if((a.height<0&&b.height>0)||(a.height>0&&b.height<0)){
            const double t=a.height/(a.height-b.height);
            points.push_back({plus(a.p,scale(minus(b.p,a.p),t)),0,a.mask&b.mask});
        }
    }
    if(points.size()<4)return {};
    Vec3 center{};for(const auto& p:points)center=plus(center,p.p);
    center=scale(center,1.0/points.size());
    constexpr std::array<Color,8> palette{{{72,161,219},{96,193,222},{71,183,151},{95,213,162},
        {199,127,204},{226,139,157},{234,163,85},{244,198,101}}};
    TesseractSlice result;
    std::vector<std::vector<std::size_t>> seen;
    double volume6=0;
    for(unsigned facet=0;facet<8;++facet){
        std::vector<std::size_t> ids;
        for(std::size_t i=0;i<points.size();++i)if(points[i].mask&(1u<<facet))ids.push_back(i);
        if(ids.size()<3)continue;
        // In the exact boundary case w is constant on a cubic facet. That
        // facet is the entire slice, not a surface polygon; adjacent facets
        // still produce its six boundary faces.
        const auto& b=basis[facet/2];const double sign=facet%2?1.0:-1.0;
        Vec3 normal{sign*b[0],sign*b[1],sign*b[2]};
        const double n=std::hypot(normal.x,normal.y,normal.z);
        if(n<=tol)continue;
        normal=scale(normal,1/n);
        if(std::find(seen.begin(),seen.end(),ids)!=seen.end())continue;
        seen.push_back(ids);
        Vec3 mid{};for(auto i:ids)mid=plus(mid,points[i].p);mid=scale(mid,1.0/ids.size());
        const Vec3 axis=std::abs(normal.x)<0.8?Vec3{1,0,0}:Vec3{0,1,0};
        auto u=cross(axis,normal);u=scale(u,1/std::hypot(u.x,u.y,u.z));
        const auto v=cross(normal,u);
        auto angle=[&](std::size_t i){const auto d=minus(points[i].p,mid);return std::atan2(dot(d,v),dot(d,u));};
        std::sort(ids.begin(),ids.end(),[&](auto a,auto b){const auto x=angle(a),y=angle(b);return x==y?a<b:x<y;});
        for(std::size_t i=1;i+1<ids.size();++i){
            const auto a=minus(points[ids[0]].p,center),q=minus(points[ids[i]].p,center),
                c=minus(points[ids[i+1]].p,center);
            const auto e1=minus(q,a),e2=minus(c,a);
            const double area=dot(cross(e1,e2),normal);
            if(!(area>0))continue;
            volume6+=dot(a,cross(q,c));
            result.faces.push_back({{ids[0],ids[i],ids[i+1]},palette[facet]});
            result.facets.push_back(facet);
        }
    }
    // Lower-dimensional tangent sections do not produce a solid mesh.
    // Use a relative bounding-box volume bound rather than an absolute
    // physical measurement, which would erase small legitimate boxes.
    Vec3 lo=points.front().p,hi=lo;
    for(const auto& p:points){
        lo={std::min(lo.x,p.p.x),std::min(lo.y,p.p.y),std::min(lo.z,p.p.z)};
        hi={std::max(hi.x,p.p.x),std::max(hi.y,p.p.y),std::max(hi.z,p.p.z)};
    }
    const auto size=minus(hi,lo);
    if(!(volume6>tol*size.x*size.y*size.z)||result.faces.size()<4)return {};
    // A triangle mesh must be closed. Near-degenerate numerical cases are
    // treated as empty rather than returning broken topology.
    std::array<std::array<unsigned,48>,48> adjacency{};
    for(const auto& f:result.faces)for(unsigned edge=0;edge<3;++edge){
        const auto a=f.indices[edge],b=f.indices[(edge+1)%3];
        ++adjacency[a][b];
    }
    for(std::size_t a=0;a<points.size();++a){
        bool used=false;
        for(std::size_t b=0;b<points.size();++b){
            if(adjacency[a][b]!=adjacency[b][a]||adjacency[a][b]>1)return {};
            used=used||adjacency[a][b]!=0;
        }
        if(!used)return {};
    }
    result.vertices.reserve(points.size());
    for(const auto& p:points){
        auto xyz=plus(scale(p.p,largest),{translation.x,translation.y,translation.z});
        validate(xyz);
        for(auto prior:result.vertices)if(prior.x==xyz.x&&prior.y==xyz.y&&prior.z==xyz.z)
            throw std::runtime_error("Slice vertices collapse at this translation and scale.");
        result.vertices.push_back(xyz);
    }
    return result;
}
void line4(Handle id,Vec4 a,Vec4 b,double distance,Color color) {
    validate(a);validate(b);
    const double max_w=distance-near4(distance);
    auto& e=engine();std::lock_guard lock(e.mutex);auto& canvas=e.get_write(id);
    draw_line4(canvas,a,b,distance,max_w,color);
}

void triangle4(Handle id,Vec4 a,Vec4 b,Vec4 c,double distance,Color color) {
    validate(a);validate(b);validate(c);
    const double max_w=distance-near4(distance);
    auto& e=engine();std::lock_guard lock(e.mutex);
    draw_triangle4(e.get_write(id),a,b,c,distance,max_w,color);
}
void mesh4(Handle id,std::span<const Vec4> vertices,std::span<const MeshFace> faces,double distance) {
    const double max_w=distance-near4(distance);
    validate_mesh(vertices,faces);
    auto& e=engine();std::lock_guard lock(e.mutex);auto& c=e.get_write(id);
    for(const auto& f:faces)
        draw_triangle4(c,vertices[f.indices[0]],vertices[f.indices[1]],vertices[f.indices[2]],distance,max_w,f.color);
}


} // namespace raven::graphics
