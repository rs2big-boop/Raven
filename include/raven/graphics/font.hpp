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
struct Stats {std::size_t glyphs,mask_bytes,file_bytes;std::uint64_t hits,misses,evictions;};
struct GlyphView {int x,y,width,height;std::span<const std::uint8_t> mask;};
using GlyphVisitor=void(*)(const void*,GlyphView);

// Optional runtime FreeType 2. Text is a single logical left-to-right run;
// shaping, bidi, fallback fonts and grapheme handling require a later layer.
bool available();
Handle load(const std::string& path,int pixels);
void close(Handle);
void validate(Handle);
Metrics measure(Handle,std::string_view);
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
