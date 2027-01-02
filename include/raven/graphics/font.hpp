#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace raven::graphics::font {

using Handle=std::uint32_t;
struct Metrics {int width,line_height,ascender;};
struct SelectionSpan {int begin,end;};
struct CaretPosition {std::size_t byte;int x;bool trailing;};
struct Stats {
    std::size_t glyphs,mask_bytes,file_bytes;
    std::uint64_t hits,misses,evictions;
    std::size_t shaped_runs,shape_bytes;
    std::uint64_t shape_hits,shape_misses,shape_evictions;
};
struct GlyphView {int x,y,width,height;std::span<const std::uint8_t> mask;};
using GlyphVisitor=void(*)(const void*,GlyphView);

// Optional runtime FreeType 2. Basic fonts retain logical LTR layout.
// Shaped fonts opt into HarfBuzz + FriBidi single-line shaping and bidi.
bool available();
bool shaping_available();
Handle load(const std::string& path,int pixels);
Handle load_shaped(const std::string& path,int pixels);
void close(Handle);
void validate(Handle);
Metrics measure(Handle,std::string_view);
int caret(Handle,std::string_view,std::size_t logical_byte);
CaretPosition visual_caret(Handle,std::string_view,std::size_t logical_byte,bool trailing=false);
CaretPosition move_visual(Handle,std::string_view,std::size_t logical_byte,bool trailing,int direction);
CaretPosition hit_visual(Handle,std::string_view,int x);
// Bounded text-field range, grapheme-aligned; returns sorted disjoint visual spans.
std::size_t selection_spans(Handle,std::string_view,std::size_t begin,std::size_t end,std::span<SelectionSpan>);
// Synchronous non-owning callback, valid only during layout. Avoids a heap
// allocation per label. Visitor must not re-enter the font registry.
Metrics layout(Handle,std::string_view,const void*,GlyphVisitor);
template<class Visitor>
Metrics layout(Handle h,std::string_view text,const Visitor& visitor){
    return layout(h,text,std::addressof(visitor),[](const void* context,GlyphView glyph){
        (*static_cast<const Visitor*>(context))(glyph);
    });
}
Stats stats(Handle);

}
