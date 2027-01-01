#include "raven/graphics/font.hpp"
#include "raven/graphics/utf8.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

#ifdef RAVEN_FREETYPE_HEADERS
#include <ft2build.h>
#include FT_FREETYPE_H
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <list>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#endif

namespace raven::graphics::font {
namespace {
[[noreturn]] void unavailable(){throw std::runtime_error("FreeType font support unavailable (install FreeType 2 and build with its headers).");}
#ifdef RAVEN_FREETYPE_HEADERS
constexpr std::size_t max_file=16u*1024u*1024u,max_files=64u*1024u*1024u;
constexpr std::size_t max_masks=1024u*1024u,max_glyphs=512,max_fonts=16;
constexpr std::size_t max_text=4096;
class Library {
public:
#ifdef _WIN32
    using Native=HMODULE;
#else
    using Native=void*;
#endif
    Native native=nullptr;
    FT_Library library=nullptr;
    decltype(&FT_Init_FreeType) init=nullptr;
    decltype(&FT_Done_FreeType) done=nullptr;
    decltype(&FT_Library_Version) version=nullptr;
    decltype(&FT_New_Memory_Face) new_face=nullptr;
    decltype(&FT_Done_Face) done_face=nullptr;
    decltype(&FT_Select_Charmap) select_charmap=nullptr;
    decltype(&FT_Set_Pixel_Sizes) set_size=nullptr;
    decltype(&FT_Get_Char_Index) char_index=nullptr;
    decltype(&FT_Load_Glyph) load_glyph=nullptr;
    decltype(&FT_Render_Glyph) render_glyph=nullptr;
    decltype(&FT_Get_Kerning) kerning=nullptr;
    ~Library(){unload();}
    bool load(){
        if(library)return true;
        const auto* override_path=std::getenv("RAVEN_FREETYPE_LIBRARY");
#ifdef _WIN32
        const char* names[]={"freetype.dll","libfreetype-6.dll"};
#elif defined(__APPLE__)
        const char* names[]={"libfreetype.6.dylib","libfreetype.dylib",
            "/opt/homebrew/lib/libfreetype.6.dylib","/usr/local/lib/libfreetype.6.dylib"};
#else
        const char* names[]={"libfreetype.so.6","libfreetype.so"};
#endif
        if(override_path&&*override_path)native=open(override_path);
        else for(auto name:names)if((native=open(name)))break;
        if(!native)return false;
        if(!bind(init,"FT_Init_FreeType")||!bind(done,"FT_Done_FreeType")||
           !bind(version,"FT_Library_Version")||!bind(new_face,"FT_New_Memory_Face")||
           !bind(done_face,"FT_Done_Face")||!bind(select_charmap,"FT_Select_Charmap")||
           !bind(set_size,"FT_Set_Pixel_Sizes")||!bind(char_index,"FT_Get_Char_Index")||
           !bind(load_glyph,"FT_Load_Glyph")||!bind(render_glyph,"FT_Render_Glyph")||
           !bind(kerning,"FT_Get_Kerning")||init(&library)){
            unload();return false;
        }
        FT_Int major=0,minor=0,patch=0;version(library,&major,&minor,&patch);
        if(major!=2){unload();return false;}
        return true;
    }
private:
    static Native open(const char* path){
#ifdef _WIN32
        return LoadLibraryA(path);
#else
        return dlopen(path,RTLD_NOW|RTLD_LOCAL);
#endif
    }
    template<class T> bool bind(T& fn,const char* name){
#ifdef _WIN32
        fn=reinterpret_cast<T>(GetProcAddress(native,name));
#else
        fn=reinterpret_cast<T>(dlsym(native,name));
#endif
        return fn!=nullptr;
    }
    void unload(){
        if(library&&done)done(library);
        library=nullptr;
        if(native){
#ifdef _WIN32
            FreeLibrary(native);
#else
            dlclose(native);
#endif
        }
        native=nullptr;
    }
};
int pixel_floor(FT_Pos n){
    if(n< -262144||n>262144)throw std::runtime_error("Font metric out of range.");
    return static_cast<int>(n>=0?n/64:-((-n+63)/64));
}
int pixel_ceil(FT_Pos n){
    if(n< -262144||n>262144)throw std::runtime_error("Font metric out of range.");
    return static_cast<int>(n>=0?(n+63)/64:n/64);
}
struct Glyph {
    FT_UInt index=0;
    int left=0,top=0,width=0,height=0,advance=0;
    std::vector<std::uint8_t> alpha;
};
struct Face {
    Library& lib;
    std::vector<FT_Byte> data;
    FT_Face face=nullptr;
    int ascender=0,line_height=0;
    std::list<Glyph> lru;
    std::unordered_map<FT_UInt,decltype(lru.begin())> by_index;
    std::size_t mask_bytes=0;
    std::uint64_t hits=0,misses=0,evictions=0;
    Face(Library& library,std::vector<FT_Byte> bytes,int pixels):lib(library),data(std::move(bytes)){
        if(lib.new_face(lib.library,data.data(),static_cast<FT_Long>(data.size()),0,&face)||!face)
            throw std::runtime_error("Unable to open font face.");
        try{
            if(!FT_IS_SCALABLE(face)||lib.select_charmap(face,FT_ENCODING_UNICODE)||lib.set_size(face,0,static_cast<FT_UInt>(pixels)))
                throw std::runtime_error("Font has no usable Unicode character map or size.");
            ascender=pixel_ceil(face->size->metrics.ascender);
            line_height=std::max(1,pixel_ceil(face->size->metrics.height));
            if(ascender<0||ascender>1024||line_height>1024)
                throw std::runtime_error("Font line metric out of range.");
        }catch(...){lib.done_face(face);face=nullptr;throw;}
    }
    ~Face(){if(face)lib.done_face(face);}
    const Glyph& glyph(FT_UInt index){
        if(auto it=by_index.find(index);it!=by_index.end()){
            ++hits;lru.splice(lru.begin(),lru,it->second);return *lru.begin();
        }
        ++misses;
        // Scalable outlines only, normal grayscale rendering. Do not accept
        // embedded color/bitmap formats with a different storage layout.
        if(lib.load_glyph(face,index,FT_LOAD_DEFAULT|FT_LOAD_NO_BITMAP)||
           lib.render_glyph(face->glyph,FT_RENDER_MODE_NORMAL))
            throw std::runtime_error("Unable to rasterize font glyph.");
        const auto slot=face->glyph;
        const auto& bitmap=slot->bitmap;
        const auto pitch=static_cast<std::int64_t>(bitmap.pitch);
        const auto stride=pitch>=0?pitch:-pitch;
        if(bitmap.width>512||bitmap.rows>512||stride>4096||
           slot->bitmap_left< -4096||slot->bitmap_left>4096||
           slot->bitmap_top< -4096||slot->bitmap_top>4096)
            throw std::runtime_error("Font glyph bitmap exceeds resource bounds.");
        Glyph g;g.index=index;g.left=slot->bitmap_left;g.top=slot->bitmap_top;
        g.width=static_cast<int>(bitmap.width);g.height=static_cast<int>(bitmap.rows);
        g.advance=pixel_ceil(slot->advance.x);
        if(g.advance<0)throw std::runtime_error("Negative font glyph advance.");
        if(g.width&&g.height){
            if(!bitmap.buffer||bitmap.pixel_mode!=FT_PIXEL_MODE_GRAY||
               bitmap.num_grays!=256||pitch<g.width)
                throw std::runtime_error("Unsupported font bitmap format.");
            g.alpha.resize(static_cast<std::size_t>(g.width)*g.height);
            for(int y=0;y<g.height;++y){
                const auto* row=bitmap.buffer+static_cast<std::size_t>(y)*static_cast<std::size_t>(stride);
                std::copy_n(row,g.width,g.alpha.data()+static_cast<std::size_t>(y)*g.width);
            }
        }
        while(!lru.empty()&&(lru.size()>=max_glyphs||mask_bytes+g.alpha.size()>max_masks)){
            by_index.erase(lru.back().index);mask_bytes-=lru.back().alpha.size();lru.pop_back();++evictions;
        }
        lru.push_front(std::move(g));
        try{by_index.emplace(index,lru.begin());}catch(...){lru.pop_front();throw;}
        mask_bytes+=lru.front().alpha.size();return lru.front();
    }
    Metrics layout(std::string_view text,const void* context,GlyphVisitor visit){
        if(text.size()>max_text||!detail::single_line_utf8(text))
            throw std::runtime_error("Font text requires up to 4096 bytes of valid single-line UTF-8.");
        int pen=0;FT_UInt previous=0;
        for(std::size_t p=0;p<text.size();){
            const auto n=detail::utf8_width(text,p);
            auto cp=static_cast<std::uint32_t>(static_cast<unsigned char>(text[p]));
            if(n>1){cp &= n==2?31u:n==3?15u:7u;
                for(std::size_t i=1;i<n;++i)cp=(cp<<6)|(static_cast<unsigned char>(text[p+i])&63u);}
            p+=n;
            auto index=lib.char_index(face,cp);
            if(previous&&index&&FT_HAS_KERNING(face)){
                FT_Vector k{};
                if(!lib.kerning(face,previous,index,FT_KERNING_DEFAULT,&k))pen+=pixel_floor(k.x);
            }
            const auto& g=glyph(index);
            if(visit&&!g.alpha.empty())visit(context,{pen+g.left,ascender-g.top,g.width,g.height,g.alpha});
            pen+=g.advance;previous=index;
        }
        return {std::max(0,pen),line_height,ascender};
    }
};
struct Registry {
    std::mutex mutex;
    Library lib; // must outlive faces
    std::unordered_map<Handle,std::unique_ptr<Face>> faces;
    std::size_t file_bytes=0;
    Handle next=1;
    Face& get(Handle h){
        auto it=faces.find(h);if(it==faces.end())throw std::runtime_error("Invalid or closed font handle.");
        return *it->second;
    }
};
Registry& registry(){static Registry r;return r;}
#endif
}

bool available(){
#ifdef RAVEN_FREETYPE_HEADERS
    auto& r=registry();std::lock_guard lock(r.mutex);return r.lib.load();
#else
    return false;
#endif
}
Handle load(const std::string& path,int pixels){
#ifdef RAVEN_FREETYPE_HEADERS
    if(pixels<4||pixels>128||path.empty()||path.size()>4096||path.find('\0')!=std::string::npos)
        throw std::runtime_error("Font requires a path and pixel size 4..128.");
    auto& r=registry();std::lock_guard lock(r.mutex);
    if(!r.lib.load())unavailable();
    if(r.faces.size()>=max_fonts||r.next>static_cast<Handle>(std::numeric_limits<int>::max()))
        throw std::runtime_error("Font handle capacity exceeded.");
    std::ifstream in(std::filesystem::path(std::u8string(path.begin(),path.end())),std::ios::binary|std::ios::ate);
    if(!in)throw std::runtime_error("Unable to read font file.");
    const auto end=in.tellg();
    if(end<=0||end>static_cast<std::streamoff>(max_file)||r.file_bytes+static_cast<std::size_t>(end)>max_files)
        throw std::runtime_error("Font file exceeds resource bounds.");
    std::vector<FT_Byte> data(static_cast<std::size_t>(end));
    in.seekg(0);if(!in.read(reinterpret_cast<char*>(data.data()),static_cast<std::streamsize>(data.size())))
        throw std::runtime_error("Unable to read complete font file.");
    const auto bytes=data.size();
    auto face=std::make_unique<Face>(r.lib,std::move(data),pixels);
    const auto id=r.next;r.faces.emplace(id,std::move(face));++r.next;r.file_bytes+=bytes;
    return id;
#else
    (void)path;(void)pixels;unavailable();
#endif
}
void close(Handle h){
#ifdef RAVEN_FREETYPE_HEADERS
    auto& r=registry();std::lock_guard lock(r.mutex);r.file_bytes-=r.get(h).data.size();r.faces.erase(h);
#else
    (void)h;unavailable();
#endif
}
void validate(Handle h){
#ifdef RAVEN_FREETYPE_HEADERS
    auto& r=registry();std::lock_guard lock(r.mutex);(void)r.get(h);
#else
    (void)h;unavailable();
#endif
}
Metrics layout(Handle h,std::string_view text,const void* context,GlyphVisitor visit){
#ifdef RAVEN_FREETYPE_HEADERS
    auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).layout(text,context,visit);
#else
    (void)h;(void)text;(void)context;(void)visit;unavailable();
#endif
}
Metrics measure(Handle h,std::string_view text){return layout(h,text,nullptr,nullptr);}
Stats stats(Handle h){
#ifdef RAVEN_FREETYPE_HEADERS
    auto& r=registry();std::lock_guard lock(r.mutex);auto& f=r.get(h);
    return {f.lru.size(),f.mask_bytes,f.data.size(),f.hits,f.misses,f.evictions};
#else
    (void)h;unavailable();
#endif
}

}
