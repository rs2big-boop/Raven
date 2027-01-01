#include "raven/graphics/font.hpp"
#include "raven/graphics/utf8.hpp"
#include "raven/graphics/shaping.hpp"
#include "raven/graphics/grapheme.hpp"

#include <algorithm>
#include <array>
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
constexpr std::size_t max_text=4096,max_shape_bytes=256u*1024u,max_shape_runs=64;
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
        const char* names[]={"freetype.dll","libfreetype-6.dll","freetype-6.dll"};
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
struct ShapedEntry {
    std::string text;
    shaping::Layout layout;
    std::size_t bytes() const{return text.capacity()+layout.bytes();}
};
struct Face {
    Library& lib;
    std::vector<FT_Byte> data;
    FT_Face face=nullptr;
    std::unique_ptr<shaping::Font> shaper;
    int ascender=0,line_height=0;
    std::list<Glyph> lru;
    std::unordered_map<FT_UInt,decltype(lru.begin())> by_index;
    std::size_t mask_bytes=0;
    std::uint64_t hits=0,misses=0,evictions=0;
    std::list<ShapedEntry> shape_lru;
    std::unordered_map<std::string_view,decltype(shape_lru.begin())> by_text;
    std::size_t shape_bytes=0;
    std::uint64_t shape_hits=0,shape_misses=0,shape_evictions=0;
    Face(Library& library,std::vector<FT_Byte> bytes,int pixels,bool shaped):lib(library),data(std::move(bytes)){
        if(lib.new_face(lib.library,data.data(),static_cast<FT_Long>(data.size()),0,&face)||!face)
            throw std::runtime_error("Unable to open font face.");
        try{
            if(!FT_IS_SCALABLE(face)||lib.select_charmap(face,FT_ENCODING_UNICODE)||lib.set_size(face,0,static_cast<FT_UInt>(pixels)))
                throw std::runtime_error("Font has no usable Unicode character map or size.");
            ascender=pixel_ceil(face->size->metrics.ascender);
            line_height=std::max(1,pixel_ceil(face->size->metrics.height));
            if(ascender<0||ascender>1024||line_height>1024)
                throw std::runtime_error("Font line metric out of range.");
            if(shaped)shaper=shaping::create(data,pixels);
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
    const shaping::Layout& shaped_layout(std::string_view text){
        static const shaping::Layout empty;
        if(text.empty())return empty;
        if(auto it=by_text.find(text);it!=by_text.end()){
            ++shape_hits;shape_lru.splice(shape_lru.begin(),shape_lru,it->second);return shape_lru.front().layout;
        }
        ++shape_misses;
        ShapedEntry entry{std::string(text),shaper->layout(text)};
        const auto bytes=entry.bytes();
        if(bytes>max_shape_bytes)throw std::runtime_error("Shaped layout exceeds cache capacity.");
        while(!shape_lru.empty()&&(shape_lru.size()>=max_shape_runs||shape_bytes+bytes>max_shape_bytes)){
            by_text.erase(shape_lru.back().text);shape_bytes-=shape_lru.back().bytes();
            shape_lru.pop_back();++shape_evictions;
        }
        shape_lru.push_front(std::move(entry));
        try{by_text.emplace(std::string_view(shape_lru.front().text),shape_lru.begin());}catch(...){shape_lru.pop_front();throw;}
        shape_bytes+=shape_lru.front().bytes();return shape_lru.front().layout;
    }
    Metrics layout(std::string_view text,const void* context,GlyphVisitor visit){
        if(text.size()>max_text)throw std::runtime_error("Font text exceeds 4096 bytes.");
        // A shaped cache hit is already validated. The shaper validates
        // every cache miss; do not rescan hot shaped labels on every paint.
        if(shaper){
            const auto& shaped=shaped_layout(text);
            if(visit)for(const auto& p:shaped.glyphs){
                if(p.index>=static_cast<std::uint64_t>(face->num_glyphs))throw std::runtime_error("Invalid shaped glyph index.");
                const auto& g=glyph(p.index);
                if(!g.alpha.empty())visit(context,{p.x+g.left,ascender+p.y-g.top,g.width,g.height,g.alpha});
            }
            return {shaped.width,line_height,ascender};
        }
        if(!detail::single_line_utf8(text))throw std::runtime_error("Font text requires valid single-line UTF-8.");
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
    CaretPosition hit(std::string_view text,int x){
        if(text.size()>max_text)throw std::runtime_error("Font text exceeds 4096 bytes.");
        if(shaper){
            const auto p=shaped_layout(text).hit_visual(x);return {p.byte,p.x,p.trailing};
        }
        if(!detail::single_line_utf8(text))throw std::runtime_error("Font text requires valid single-line UTF-8.");
        // One glyph-metric pass; don't remeasure every prefix separately.
        const auto boundaries=grapheme::boundaries(text);
        std::size_t boundary=1;
        int pen=0;FT_UInt previous=0;CaretPosition best{0,0,false};
        auto distance=[&](int value){const auto delta=static_cast<std::int64_t>(x)-value;return delta<0?-delta:delta;};
        for(std::size_t p=0;p<text.size();){
            const auto n=detail::utf8_width(text,p);
            auto cp=static_cast<std::uint32_t>(static_cast<unsigned char>(text[p]));
            if(n>1){cp &= n==2?31u:n==3?15u:7u;
                for(std::size_t i=1;i<n;++i)cp=(cp<<6)|(static_cast<unsigned char>(text[p+i])&63u);}
            p+=n;
            auto index=lib.char_index(face,cp);
            if(previous&&index&&FT_HAS_KERNING(face)){
                FT_Vector k{};if(!lib.kerning(face,previous,index,FT_KERNING_DEFAULT,&k))pen+=pixel_floor(k.x);
            }
            pen+=glyph(index).advance;previous=index;
            if(boundary<boundaries.size()&&p==boundaries[boundary]){
                const int px=std::max(0,pen);
                if(distance(px)<distance(best.x)||(distance(px)==distance(best.x)&&px<best.x))best={p,px,false};
                ++boundary;
            }
        }
        return best;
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
bool shaping_available(){return available()&&shaping::available();}
namespace {
Handle load_impl(const std::string& path,int pixels,bool shaped){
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
    auto face=std::make_unique<Face>(r.lib,std::move(data),pixels,shaped);
    const auto id=r.next;r.faces.emplace(id,std::move(face));++r.next;r.file_bytes+=bytes;
    return id;
#else
    (void)path;(void)pixels;(void)shaped;unavailable();
#endif
}
}
Handle load(const std::string& path,int pixels){return load_impl(path,pixels,false);}
Handle load_shaped(const std::string& path,int pixels){return load_impl(path,pixels,true);}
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
CaretPosition visual_caret(Handle h,std::string_view text,std::size_t byte,bool trailing){
#ifdef RAVEN_FREETYPE_HEADERS
    if(text.size()>max_text||byte>text.size()||
       (byte<text.size()&&(static_cast<unsigned char>(text[byte])&0xc0)==0x80))
        throw std::runtime_error("Font caret requires a valid UTF-8 byte boundary.");
    auto& r=registry();std::lock_guard lock(r.mutex);auto& f=r.get(h);
    if(f.shaper){auto p=f.shaped_layout(text).visual_caret(byte,trailing);return {p.byte,p.x,p.trailing};}
    if(!detail::single_line_utf8(text))throw std::runtime_error("Font caret requires valid single-line UTF-8.");
    return {byte,f.layout(text.substr(0,byte),nullptr,nullptr).width,false};
#else
    (void)h;(void)text;(void)byte;(void)trailing;unavailable();
#endif
}
int caret(Handle h,std::string_view text,std::size_t byte){return visual_caret(h,text,byte).x;}
CaretPosition move_visual(Handle h,std::string_view text,std::size_t byte,bool trailing,int direction){
#ifdef RAVEN_FREETYPE_HEADERS
    if(text.size()>max_text||byte>text.size()||(direction!= -1&&direction!=1))
        throw std::runtime_error("Visual caret movement requires a grapheme boundary and direction -1 or 1.");
    auto& r=registry();std::lock_guard lock(r.mutex);auto& f=r.get(h);
    if(f.shaper){auto p=f.shaped_layout(text).move_visual(byte,trailing,direction);return {p.byte,p.x,p.trailing};}
    if(!detail::single_line_utf8(text)||grapheme::at_or_after(text,byte)!=byte)
        throw std::runtime_error("Visual caret movement requires a grapheme boundary.");
    const auto next=direction<0?grapheme::previous(text,byte):grapheme::next(text,byte);
    return {next,f.layout(text.substr(0,next),nullptr,nullptr).width,false};
#else
    (void)h;(void)text;(void)byte;(void)trailing;(void)direction;unavailable();
#endif
}
CaretPosition hit_visual(Handle h,std::string_view text,int x){
#ifdef RAVEN_FREETYPE_HEADERS
    auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).hit(text,x);
#else
    (void)h;(void)text;(void)x;unavailable();
#endif
}
std::size_t selection_spans(Handle h,std::string_view text,std::size_t begin,std::size_t end,std::span<SelectionSpan> out){
#ifdef RAVEN_FREETYPE_HEADERS
    if(text.size()>256||begin>end||end>text.size()||!detail::single_line_utf8(text)||
       grapheme::at_or_after(text,begin)!=begin||grapheme::at_or_after(text,end)!=end)
        throw std::runtime_error("Font selection requires a bounded grapheme range.");
    auto& r=registry();std::lock_guard lock(r.mutex);auto& f=r.get(h);
    if(begin==end)return 0;
    if(!f.shaper){
        if(out.empty())throw std::runtime_error("Insufficient selection span storage.");
        const int a=f.layout(text.substr(0,begin),nullptr,nullptr).width;
        const int b=f.layout(text.substr(0,end),nullptr,nullptr).width;
        out[0]={std::min(a,b),std::max(a,b)};return a!=b?1:0;
    }
    const auto& shaped=f.shaped_layout(text);
    const auto boundaries=grapheme::boundaries(text);
    // Map both affinities once. At mixed-direction boundaries the
    // next grapheme's leading stop is not the previous one's trailing.
    struct Stops {int leading=-1,trailing=-1;};
    std::array<Stops,257> stops{};
    for(const auto& p:shaped.stops){
        auto& slot=stops[p.byte];(p.trailing?slot.trailing:slot.leading)=p.x;
    }
    auto x=[&](std::size_t byte,bool trailing){
        const auto& p=stops[byte];
        const int match=trailing?p.trailing:p.leading,alt=trailing?p.leading:p.trailing;
        return match>=0?match:(alt>=0?alt:shaped.visual_caret(byte,trailing).x);
    };
    std::size_t n=0;
    for(auto it=std::lower_bound(boundaries.begin(),boundaries.end(),begin);*it<end;++it){
        const int a=x(*it,false),b=x(*(it+1),true);
        if(a==b)continue;
        if(n==out.size())throw std::runtime_error("Insufficient selection span storage.");
        out[n++]={std::min(a,b),std::max(a,b)};
    }
    if(!n)return 0;
    std::sort(out.begin(),out.begin()+n,[](auto a,auto b){return a.begin<b.begin;});
    std::size_t merged=0;
    for(std::size_t i=0;i<n;++i){
        if(merged&&out[i].begin<=out[merged-1].end)out[merged-1].end=std::max(out[merged-1].end,out[i].end);
        else out[merged++]=out[i];
    }
    return merged;
#else
    (void)h;(void)text;(void)begin;(void)end;(void)out;unavailable();
#endif
}
Stats stats(Handle h){
#ifdef RAVEN_FREETYPE_HEADERS
    auto& r=registry();std::lock_guard lock(r.mutex);auto& f=r.get(h);
    return {f.lru.size(),f.mask_bytes,f.data.size(),f.hits,f.misses,f.evictions,
        f.shape_lru.size(),f.shape_bytes,f.shape_hits,f.shape_misses,f.shape_evictions};
#else
    (void)h;unavailable();
#endif
}

}
