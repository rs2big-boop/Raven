#include "raven/graphics/shaping.hpp"
#include "raven/graphics/utf8.hpp"
#include "raven/graphics/grapheme.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>
#ifdef RAVEN_SHAPING_HEADERS
#include <hb.h>
#include <hb-ot.h>
#include <fribidi.h>
#include <cstdlib>
#include <mutex>
#include <numeric>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#endif

namespace raven::graphics::shaping {
namespace {
[[noreturn]] void unavailable(){throw std::runtime_error("Text shaping unavailable (build with HarfBuzz and FriBidi headers and install both runtimes).");}
#ifdef RAVEN_SHAPING_HEADERS
constexpr std::size_t max_text=4096,max_glyphs=8192;
class Library {
#ifdef _WIN32
    HMODULE native=nullptr;
#else
    void* native=nullptr;
#endif
public:
    ~Library(){
#ifdef _WIN32
        if(native)FreeLibrary(native);
#else
        if(native)dlclose(native);
#endif
    }
    bool open(const char* path){
#ifdef _WIN32
        native=LoadLibraryA(path);
#else
        native=dlopen(path,RTLD_NOW|RTLD_LOCAL);
#endif
        return native!=nullptr;
    }
    bool open(const char* variable,std::span<const char* const> names){
        if(const auto* override_path=std::getenv(variable);override_path&&*override_path)
            return open(override_path);
        for(auto name:names)if(open(name))return true;
        return false;
    }
    template<class T> bool bind(T& fn,const char* name){
#ifdef _WIN32
        fn=reinterpret_cast<T>(GetProcAddress(native,name));
#else
        fn=reinterpret_cast<T>(dlsym(native,name));
#endif
        return fn!=nullptr;
    }
};
struct Api {
    Library hb,fb;
#define MEMBER(name) decltype(&name) name##_fn=nullptr
    MEMBER(hb_blob_create);MEMBER(hb_blob_destroy);MEMBER(hb_face_create);MEMBER(hb_face_destroy);
    MEMBER(hb_face_get_glyph_count);MEMBER(hb_font_create);MEMBER(hb_font_destroy);
    MEMBER(hb_ot_font_set_funcs);MEMBER(hb_font_set_scale);MEMBER(hb_font_set_ppem);
    MEMBER(hb_ot_layout_get_ligature_carets);
    MEMBER(hb_buffer_create);MEMBER(hb_buffer_destroy);MEMBER(hb_buffer_reset);
    MEMBER(hb_buffer_add_utf8);MEMBER(hb_buffer_set_direction);MEMBER(hb_buffer_set_script);
    MEMBER(hb_buffer_set_language);MEMBER(hb_buffer_set_cluster_level);MEMBER(hb_language_from_string);
    MEMBER(hb_shape);MEMBER(hb_buffer_get_glyph_infos);MEMBER(hb_buffer_get_glyph_positions);
    MEMBER(hb_buffer_allocation_successful);MEMBER(hb_unicode_funcs_get_default);MEMBER(hb_unicode_script);
    MEMBER(fribidi_get_bidi_types);MEMBER(fribidi_get_bracket_types);
    MEMBER(fribidi_get_par_embedding_levels_ex);MEMBER(fribidi_reorder_line);
#undef MEMBER
    bool load(){
#ifdef _WIN32
        const char* hb_names[]={"harfbuzz.dll","libharfbuzz-0.dll","harfbuzz-0.dll"};
        const char* fb_names[]={"fribidi.dll","libfribidi-0.dll","fribidi-0.dll"};
#elif defined(__APPLE__)
        const char* hb_names[]={"libharfbuzz.0.dylib","libharfbuzz.dylib","/opt/homebrew/lib/libharfbuzz.0.dylib","/usr/local/lib/libharfbuzz.0.dylib"};
        const char* fb_names[]={"libfribidi.0.dylib","libfribidi.dylib","/opt/homebrew/lib/libfribidi.0.dylib","/usr/local/lib/libfribidi.0.dylib"};
#else
        const char* hb_names[]={"libharfbuzz.so.0","libharfbuzz.so"};
        const char* fb_names[]={"libfribidi.so.0","libfribidi.so"};
#endif
        if(!hb.open("RAVEN_HARFBUZZ_LIBRARY",hb_names)||!fb.open("RAVEN_FRIBIDI_LIBRARY",fb_names))return false;
        // Older compatible HarfBuzz runtimes may omit GDEF caret querying.
        // In that case the layout interpolates inside ligatures.
        hb.bind(hb_ot_layout_get_ligature_carets_fn,"hb_ot_layout_get_ligature_carets");
#define HB(name) hb.bind(name##_fn,#name)
#define FB(name) fb.bind(name##_fn,#name)
        return HB(hb_blob_create)&&HB(hb_blob_destroy)&&HB(hb_face_create)&&HB(hb_face_destroy)&&
            HB(hb_face_get_glyph_count)&&HB(hb_font_create)&&HB(hb_font_destroy)&&
            HB(hb_ot_font_set_funcs)&&HB(hb_font_set_scale)&&HB(hb_font_set_ppem)&&
            HB(hb_buffer_create)&&HB(hb_buffer_destroy)&&HB(hb_buffer_reset)&&
            HB(hb_buffer_add_utf8)&&HB(hb_buffer_set_direction)&&HB(hb_buffer_set_script)&&
            HB(hb_buffer_set_language)&&HB(hb_buffer_set_cluster_level)&&HB(hb_language_from_string)&&
            HB(hb_shape)&&HB(hb_buffer_get_glyph_infos)&&HB(hb_buffer_get_glyph_positions)&&
            HB(hb_buffer_allocation_successful)&&HB(hb_unicode_funcs_get_default)&&HB(hb_unicode_script)&&
            FB(fribidi_get_bidi_types)&&FB(fribidi_get_bracket_types)&&
            FB(fribidi_get_par_embedding_levels_ex)&&FB(fribidi_reorder_line);
#undef HB
#undef FB
    }
};
std::shared_ptr<Api> api(){
    static std::mutex mutex;
    static std::shared_ptr<Api> loaded;
    std::lock_guard lock(mutex);
    if(loaded)return loaded;
    auto candidate=std::make_shared<Api>();
    if(!candidate->load())return {};
    return loaded=std::move(candidate);
}
bool neutral(hb_script_t script){
    return script==HB_SCRIPT_COMMON||script==HB_SCRIPT_INHERITED||script==HB_SCRIPT_UNKNOWN||script==HB_SCRIPT_INVALID;
}
int round_pixel(std::int64_t fixed){
    constexpr std::int64_t limit=67108864;
    if(fixed< -limit||fixed>limit)throw std::runtime_error("Shaped text geometry exceeds resource bounds.");
    return static_cast<int>(fixed>=0?(fixed+32)/64:-((-fixed+32)/64));
}
std::uint32_t decode(std::string_view text,std::size_t pos,std::size_t n){
    auto cp=static_cast<std::uint32_t>(static_cast<unsigned char>(text[pos]));
    if(n>1){cp&=n==2?31u:n==3?15u:7u;for(std::size_t i=1;i<n;++i)cp=(cp<<6)|(static_cast<unsigned char>(text[pos+i])&63u);}
    return cp;
}
struct Run {std::size_t begin,end;FriBidiLevel level;hb_script_t script;};
#endif
}

CaretStop Layout::visual_caret(std::size_t logical_byte,bool trailing) const{
    const CaretStop* alternative=nullptr;
    for(const auto& stop:stops){
        if(stop.byte!=logical_byte)continue;
        if(stop.trailing==trailing)return stop;
        alternative=&stop;
    }
    if(alternative)return *alternative;
    // Preserve the earlier cluster-leading behavior for an explicit byte
    // offset inside a grapheme/shape cluster, but don't navigate to it.
    if(clusters.empty())return {static_cast<std::uint32_t>(logical_byte),rtl?width:0,trailing};
    auto it=std::upper_bound(clusters.begin(),clusters.end(),logical_byte,
        [](std::size_t p,const Cluster& c){return p<c.begin;});
    const int x=it==clusters.begin()?it->leading:
        (logical_byte>=(it-1)->end?(it-1)->trailing:(it-1)->leading);
    return {static_cast<std::uint32_t>(logical_byte),std::clamp(x,0,width),trailing};
}
CaretStop Layout::move_visual(std::size_t byte,bool trailing,int direction) const{
    if(direction!= -1&&direction!=1)throw std::runtime_error("Visual caret direction must be -1 or 1.");
    if(stops.empty()){
        if(byte)throw std::runtime_error("Visual movement requires a grapheme boundary.");
        return {0,0,false};
    }
    auto it=stops.end();
    for(auto probe=stops.begin();probe!=stops.end();++probe){
        if(probe->byte!=byte)continue;
        it=probe;
        if(probe->trailing==trailing)break;
    }
    if(it==stops.end())throw std::runtime_error("Visual movement requires a grapheme boundary.");
    if(direction<0)return it==stops.begin()?*it:*(it-1);
    return it+1==stops.end()?*it:*(it+1);
}
CaretStop Layout::hit_visual(int x) const{
    if(stops.empty())return {0,0,false};
    const auto it=std::lower_bound(stops.begin(),stops.end(),x,
        [](const CaretStop& p,int value){return p.x<value;});
    if(it==stops.begin())return *it;
    if(it==stops.end())return stops.back();
    const auto left=it-1;
    return static_cast<std::int64_t>(x)-left->x<=static_cast<std::int64_t>(it->x)-x?*left:*it;
}
int Layout::caret(std::size_t logical_byte) const{
    return visual_caret(logical_byte,false).x;
}
std::size_t Layout::bytes() const{
    return glyphs.capacity()*sizeof(Glyph)+clusters.capacity()*sizeof(Cluster)+stops.capacity()*sizeof(CaretStop);
}

struct Font::Impl {
#ifdef RAVEN_SHAPING_HEADERS
    std::shared_ptr<Api> api;
    hb_font_t* font=nullptr;
    Impl(std::shared_ptr<Api> library,std::span<const std::uint8_t> bytes,int pixels):api(std::move(library)){
        auto* blob=api->hb_blob_create_fn(reinterpret_cast<const char*>(bytes.data()),static_cast<unsigned>(bytes.size()),
                                           HB_MEMORY_MODE_READONLY,nullptr,nullptr);
        if(!blob)throw std::runtime_error("Unable to create shaping font blob.");
        auto* face=api->hb_face_create_fn(blob,0);
        api->hb_blob_destroy_fn(blob);
        if(!face)throw std::runtime_error("Unable to create shaping font face.");
        if(!api->hb_face_get_glyph_count_fn(face)){
            api->hb_face_destroy_fn(face);throw std::runtime_error("Shaping font has no glyphs.");
        }
        font=api->hb_font_create_fn(face);
        api->hb_face_destroy_fn(face);
        if(!font)throw std::runtime_error("Unable to create shaping font.");
        api->hb_ot_font_set_funcs_fn(font);
        api->hb_font_set_scale_fn(font,pixels*64,pixels*64);
        api->hb_font_set_ppem_fn(font,static_cast<unsigned>(pixels),static_cast<unsigned>(pixels));
    }
    ~Impl(){if(font)api->hb_font_destroy_fn(font);}
#endif
};

Font::Font(std::unique_ptr<Impl> impl):impl_(std::move(impl)){}
Font::~Font()=default;

bool available(){
#ifdef RAVEN_SHAPING_HEADERS
    return static_cast<bool>(api());
#else
    return false;
#endif
}
std::unique_ptr<Font> create(std::span<const std::uint8_t> bytes,int pixels){
#ifdef RAVEN_SHAPING_HEADERS
    if(bytes.empty()||bytes.size()>16u*1024u*1024u||pixels<4||pixels>128)
        throw std::runtime_error("Invalid shaping font resource.");
    auto library=api();if(!library)unavailable();
    return std::make_unique<Font>(std::make_unique<Font::Impl>(std::move(library),bytes,pixels));
#else
    (void)bytes;(void)pixels;unavailable();
#endif
}

Layout Font::layout(std::string_view text) const{
#ifdef RAVEN_SHAPING_HEADERS
    if(text.size()>max_text||!detail::single_line_utf8(text))throw std::runtime_error("Invalid shaping text.");
    Layout result;if(text.empty()){result.stops.push_back({0,0,false});return result;}
    const auto& a=*impl_->api;
    std::vector<FriBidiChar> cps;
    std::vector<std::uint32_t> offsets;
    cps.reserve(text.size());offsets.reserve(text.size()+1);
    for(std::size_t pos=0;pos<text.size();){
        const auto n=detail::utf8_width(text,pos);offsets.push_back(static_cast<std::uint32_t>(pos));
        cps.push_back(decode(text,pos,n));pos+=n;
    }
    offsets.push_back(static_cast<std::uint32_t>(text.size()));
    const std::size_t count=cps.size();const auto length=static_cast<FriBidiStrIndex>(count);
    std::vector<FriBidiCharType> types(count);
    std::vector<FriBidiBracketType> brackets(count);
    std::vector<FriBidiLevel> levels(count);
    std::vector<FriBidiStrIndex> visual(count);
    std::iota(visual.begin(),visual.end(),0);
    a.fribidi_get_bidi_types_fn(cps.data(),length,types.data());
    a.fribidi_get_bracket_types_fn(cps.data(),length,types.data(),brackets.data());
    FriBidiParType base=FRIBIDI_PAR_ON;
    if(!a.fribidi_get_par_embedding_levels_ex_fn(types.data(),brackets.data(),length,&base,levels.data())||
       !a.fribidi_reorder_line_fn(0,types.data(),length,0,base,levels.data(),nullptr,visual.data()))
        throw std::runtime_error("Bidirectional text resolution failed.");
    result.rtl=FRIBIDI_IS_RTL(base);
    // Itemize logical runs by resolved bidi level and Unicode script. Common
    // and inherited characters attach to neighboring script within a level.
    std::vector<Run> runs;
    std::vector<std::size_t> run_at(count);
    auto* unicode=a.hb_unicode_funcs_get_default_fn();
    for(std::size_t first=0;first<count;){
        std::size_t end=first+1;while(end<count&&levels[end]==levels[first])++end;
        hb_script_t script=HB_SCRIPT_COMMON;
        for(std::size_t j=first;j<end;++j){
            const auto s=a.hb_unicode_script_fn(unicode,cps[j]);
            if(!neutral(s)){script=s;break;}
        }
        std::size_t start=first;
        for(std::size_t j=first;j<end;++j){
            const auto s=a.hb_unicode_script_fn(unicode,cps[j]);
            if(!neutral(s)&&s!=script){
                for(std::size_t k=start;k<j;++k)run_at[k]=runs.size();
                if(j>start)runs.push_back({start,j,levels[first],script});
                start=j;script=s;
            }
        }
        for(std::size_t k=start;k<end;++k)run_at[k]=runs.size();
        runs.push_back({start,end,levels[first],script});first=end;
    }
    // FriBidi supplies the visual character map; collect the logical runs
    // in that order, then let HarfBuzz produce glyph order within each run.
    std::vector<bool> seen(runs.size(),false);
    std::vector<std::size_t> order;
    for(auto pos:visual){
        if(pos<0||static_cast<std::size_t>(pos)>=count)throw std::runtime_error("Invalid bidi visual index.");
        const auto run=run_at[static_cast<std::size_t>(pos)];
        if(!seen[run]){seen[run]=true;order.push_back(run);}
        else if(order.back()!=run)throw std::runtime_error("Noncontiguous bidi run.");
    }
    if(order.size()!=runs.size())throw std::runtime_error("Incomplete bidi run mapping.");
    struct Buffer {
        const Api& a;hb_buffer_t* value;
        ~Buffer(){if(value)a.hb_buffer_destroy_fn(value);}
    } buffer{a,a.hb_buffer_create_fn()};
    if(!buffer.value)throw std::runtime_error("Unable to allocate shaping buffer.");
    std::int64_t pen=0;
    struct ClusterSource {std::uint32_t byte,glyph,count;bool rtl;};
    std::vector<ClusterSource> sources;sources.reserve(count);
    result.glyphs.reserve(count);result.clusters.reserve(count);
    for(auto run_index:order){
        const auto& run=runs[run_index];const bool rtl=run.level%2!=0;
        const auto begin=offsets[run.begin],end=offsets[run.end];
        a.hb_buffer_reset_fn(buffer.value);
        a.hb_buffer_add_utf8_fn(buffer.value,text.data(),static_cast<int>(text.size()),begin,static_cast<int>(end-begin));
        a.hb_buffer_set_direction_fn(buffer.value,rtl?HB_DIRECTION_RTL:HB_DIRECTION_LTR);
        a.hb_buffer_set_script_fn(buffer.value,run.script);
        a.hb_buffer_set_language_fn(buffer.value,a.hb_language_from_string_fn("und",-1));
        a.hb_buffer_set_cluster_level_fn(buffer.value,HB_BUFFER_CLUSTER_LEVEL_MONOTONE_GRAPHEMES);
        a.hb_shape_fn(impl_->font,buffer.value,nullptr,0);
        if(!a.hb_buffer_allocation_successful_fn(buffer.value))throw std::runtime_error("Text shaping allocation failed.");
        unsigned n=0,np=0;
        const auto* info=a.hb_buffer_get_glyph_infos_fn(buffer.value,&n);
        const auto* pos=a.hb_buffer_get_glyph_positions_fn(buffer.value,&np);
        if(n!=np||n>max_glyphs-result.glyphs.size()||(n&&(!info||!pos)))
            throw std::runtime_error("Shaped glyph count exceeds resource bounds.");
        const auto cluster_begin=result.clusters.size();
        for(unsigned i=0;i<n;){
            unsigned j=i+1;
            const auto cluster=info[i].cluster;
            if(cluster<begin||cluster>=end||!std::binary_search(offsets.begin(),offsets.end(),cluster))
                throw std::runtime_error("Invalid shaping cluster.");
            while(j<n&&info[j].cluster==cluster)++j;
            const int start=round_pixel(pen);
            sources.push_back({cluster,static_cast<std::uint32_t>(result.glyphs.size()),j-i,rtl});
            for(unsigned k=i;k<j;++k){
                const auto& p=pos[k];
                // Reject excessive metrics before fixed-point addition.
                if(p.x_advance< -262144||p.x_advance>262144||p.x_offset< -262144||p.x_offset>262144||
                   p.y_offset< -262144||p.y_offset>262144)
                    throw std::runtime_error("Shaped glyph metric exceeds resource bounds.");
                result.glyphs.push_back({info[k].codepoint,cluster,round_pixel(pen+p.x_offset),-round_pixel(p.y_offset)});
                pen+=p.x_advance;
            }
            const int finish=round_pixel(pen);
            result.clusters.push_back({cluster,end,rtl?finish:start,rtl?start:finish});
            i=j;
        }
        // Cluster end is the next logical cluster (not the next visual glyph).
        auto first=result.clusters.begin()+static_cast<std::ptrdiff_t>(cluster_begin);
        std::sort(first,result.clusters.end(),[](const Cluster& l,const Cluster& r){return l.begin<r.begin;});
        for(auto it=first;it!=result.clusters.end();++it){
            const auto next=it+1;
            it->end=next==result.clusters.end()?end:next->begin;
        }
    }
    std::sort(result.clusters.begin(),result.clusters.end(),[](const Cluster& l,const Cluster& r){return l.begin<r.begin;});
    result.width=std::max(0,round_pixel(pen));
    std::sort(sources.begin(),sources.end(),[](const auto& l,const auto& r){return l.byte<r.byte;});
    const auto boundaries=grapheme::boundaries(text);
    std::vector<bool> covered(boundaries.size(),false);
    result.stops.reserve(boundaries.size());
    auto add_stop=[&](std::size_t index,int x,bool trailing){
        result.stops.push_back({static_cast<std::uint32_t>(boundaries[index]),std::clamp(x,0,result.width),trailing});
        covered[index]=true;
    };
    // Each cluster edge contributes its own affinity. Only default extended
    // grapheme boundaries become navigation stops, even inside glyph ligatures.
    for(std::size_t k=0;k<result.clusters.size();++k){
        const auto& c=result.clusters[k];
        auto first=std::lower_bound(boundaries.begin(),boundaries.end(),c.begin);
        auto last=std::upper_bound(boundaries.begin(),boundaries.end(),c.end);
        if(first==last)continue;
        if(*first==c.begin){add_stop(static_cast<std::size_t>(first-boundaries.begin()),c.leading,false);++first;}
        if(first!=last&&*(last-1)==c.end){--last;add_stop(static_cast<std::size_t>(last-boundaries.begin()),c.trailing,true);}
        const auto interior=static_cast<std::size_t>(last-first);
        if(!interior)continue;
        std::array<int,64> authored{};
        bool have_authored=false;
        const auto& source=sources[k];
        // GDEF carets are positions from the ligature glyph origin. Use
        // them only if there is one glyph and an exact set of valid stops.
        if(source.byte==c.begin&&source.count==1&&interior<=authored.size()&&
           a.hb_ot_layout_get_ligature_carets_fn){
            std::array<hb_position_t,64> raw{};
            unsigned n=static_cast<unsigned>(interior);
            const auto& glyph=result.glyphs[source.glyph];
            const auto total=a.hb_ot_layout_get_ligature_carets_fn(impl_->font,
                source.rtl?HB_DIRECTION_RTL:HB_DIRECTION_LTR,glyph.index,0,&n,raw.data());
            if(total==interior&&n==interior){
                have_authored=true;
                const auto lo=std::min(c.leading,c.trailing),hi=std::max(c.leading,c.trailing);
                for(unsigned j=0;j<n;++j){
                    if(raw[j]< -262144||raw[j]>262144){have_authored=false;break;}
                    authored[j]=glyph.x+round_pixel(raw[j]);
                    if(authored[j]<=lo||authored[j]>=hi){have_authored=false;break;}
                }
                if(have_authored){
                    std::sort(authored.begin(),authored.begin()+n);
                    if(std::adjacent_find(authored.begin(),authored.begin()+n)!=authored.begin()+n)have_authored=false;
                    if(source.rtl)std::reverse(authored.begin(),authored.begin()+n);
                }
            }
        }
        for(std::size_t j=0;j<interior;++j){
            const auto index=static_cast<std::size_t>(first-boundaries.begin())+j;
            // Fonts without an exact GDEF caret list use even interpolation
            // between the cluster edges, not a snap that hides letters.
            const int x=have_authored?authored[j]:c.leading+static_cast<int>(
                static_cast<std::int64_t>(c.trailing-c.leading)*static_cast<std::int64_t>(j+1)/static_cast<std::int64_t>(interior+1));
            add_stop(index,x,false);
        }
    }
    // Default ignorables can lack output glyphs. Compute a cluster-based
    // fallback for any remaining logical boundary before sorting.
    for(std::size_t i=0;i<boundaries.size();++i)if(!covered[i]){
        auto it=std::upper_bound(result.clusters.begin(),result.clusters.end(),boundaries[i],
            [](std::size_t p,const Cluster& c){return p<c.begin;});
        int x=0;
        if(it!=result.clusters.begin()){
            --it;x=boundaries[i]>=it->end?it->trailing:it->leading;
        }else if(it!=result.clusters.end())x=it->leading;
        add_stop(i,x,false);
    }
    std::sort(result.stops.begin(),result.stops.end(),[](const auto& l,const auto& r){
        if(l.x!=r.x)return l.x<r.x;
        if(l.byte!=r.byte)return l.byte<r.byte;
        return l.trailing<r.trailing;
    });
    result.stops.erase(std::unique(result.stops.begin(),result.stops.end(),[](const auto& l,const auto& r){
        return l.x==r.x&&l.byte==r.byte;
    }),result.stops.end());
    // Release reserved duplicate-edge capacity. Important for long text
    // under the existing bounded shaped-layout cache.
    result.stops.shrink_to_fit();
    return result;
#else
    (void)text;unavailable();
#endif
}
}
