#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace raven::graphics::shaping {

// Visual positions are pixels relative to the line's baseline. Clusters
// retain logical UTF-8 byte offsets even for right-to-left visual runs.
struct Glyph {
    std::uint32_t index,cluster;
    int x,y;
};
struct Cluster {
    std::uint32_t begin,end;
    int leading,trailing;
};
struct CaretStop {
    std::uint32_t byte;
    int x;
    bool trailing;
    bool operator==(const CaretStop&) const=default;
};
struct Layout {
    int width=0;
    bool rtl=false;
    std::vector<Glyph> glyphs;
    std::vector<Cluster> clusters; // sorted by logical byte offset
    std::vector<CaretStop> stops; // sorted by visual x, then logical byte
    CaretStop visual_caret(std::size_t logical_byte,bool trailing=false) const;
    CaretStop move_visual(std::size_t logical_byte,bool trailing,int direction) const;
    CaretStop hit_visual(int x) const;
    int caret(std::size_t logical_byte) const;
    std::size_t bytes() const;
};

// Optional HarfBuzz + FriBidi, no linked runtime dependencies. A Font's
// backing bytes must stay alive until it is destroyed.
bool available();
class Font {
public:
    struct Impl;
    explicit Font(std::unique_ptr<Impl>);
    ~Font();
    Font(const Font&)=delete;
    Font& operator=(const Font&)=delete;
    Layout layout(std::string_view) const;
private:
    std::unique_ptr<Impl> impl_;
};
std::unique_ptr<Font> create(std::span<const std::uint8_t>,int pixels);

}
