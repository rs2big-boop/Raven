#pragma once

#include <array>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <string_view>

namespace raven::graphics::detail {

// SDL2 public SDL_RendererInfo ABI. Size/offsets are independently tested
// against the actual SDL development headers, on each supported platform.
struct Sdl2RendererInfo {
    const char* name=nullptr;
    std::uint32_t flags=0;
    std::uint32_t num_texture_formats=0;
    std::uint32_t texture_formats[16]{};
    int max_texture_width=0,max_texture_height=0;
};

// SDL2's documented event union has a 56-byte stride on 32- and 64-bit
// targets. Read only the scalar fields of keyboard/mouse events; this is
// deliberately not a dependency on SDL2 development headers.
// https://wiki.libsdl.org/SDL2/SDL_Event
// https://wiki.libsdl.org/SDL2/SDL_KeyboardEvent
// https://wiki.libsdl.org/SDL2/SDL_MouseButtonEvent
// https://wiki.libsdl.org/SDL2/SDL_MouseWheelEvent
struct alignas(8) Sdl2Event {
    static_assert(sizeof(void*)<=8,"SDL2 event ABI supports 32/64-bit targets");
    std::array<std::uint8_t,56> bytes{};
    template<class T> T read(std::size_t offset) const {
        T result{};
        std::memcpy(&result,bytes.data()+offset,sizeof(T));
        return result;
    }
    std::uint32_t type() const { return read<std::uint32_t>(0); }
    std::uint32_t window_id() const { return read<std::uint32_t>(8); }
    int scancode() const { return read<std::int32_t>(16); }
    bool key_repeat() const { return bytes[13]!=0; }
    std::uint16_t key_mod() const {return read<std::uint16_t>(24);}
    // SDL_TextEditingExtEvent has an owned char* aligned after windowID.
    void* extended_text() const {return read<void*>((12+alignof(void*)-1)&~(alignof(void*)-1));}
    // SDL_DropEvent's file pointer is transferred to the GETEVENT caller.
    void* drop_text() const {return read<void*>((8+alignof(void*)-1)&~(alignof(void*)-1));}
    std::string_view text() const {
        const auto* p=reinterpret_cast<const char*>(bytes.data()+12);
        const auto* end=static_cast<const char*>(std::memchr(p,0,32));
        return end?std::string_view(p,static_cast<std::size_t>(end-p)):std::string_view{};
    }
    std::uint8_t window_event() const { return bytes[12]; }
    int window_width() const { return read<std::int32_t>(16); }
    int window_height() const { return read<std::int32_t>(20); }
    std::uint32_t motion_buttons() const { return read<std::uint32_t>(16); }
    int motion_x() const { return read<std::int32_t>(20); }
    int motion_y() const { return read<std::int32_t>(24); }
    unsigned button() const { return bytes[16]; }
    int button_x() const { return read<std::int32_t>(20); }
    int button_y() const { return read<std::int32_t>(24); }
    int wheel_y() const {return read<std::int32_t>(20);}
    std::uint32_t wheel_direction() const {return read<std::uint32_t>(24);}
    float wheel_precise_y() const {return read<float>(32);}
    int wheel_mouse_x() const {return read<std::int32_t>(36);}
    int wheel_mouse_y() const {return read<std::int32_t>(40);}
};
static_assert(sizeof(Sdl2Event)==56);
inline constexpr std::uint32_t sdl_keydown=0x300, sdl_keyup=0x301, sdl_textinput=0x303, sdl_textediting_ext=0x305;
inline constexpr std::uint32_t sdl_windowevent=0x200, sdl_motion=0x400, sdl_buttondown=0x401, sdl_buttonup=0x402, sdl_wheel=0x403;
inline constexpr std::uint8_t sdl_shown=1,sdl_exposed=3,sdl_resized=5,sdl_size_changed=6,sdl_maximized=8,sdl_restored=9,sdl_leave=11,sdl_focus_lost=13,sdl_close=14;
inline constexpr std::uint32_t sdl_primary_mask=1,sdl_wheel_flipped=1;
inline constexpr std::uint32_t sdl_dropfile=0x1000,sdl_droptext=0x1001;
struct Sdl2Version {
    std::uint8_t major=0,minor=0,patch=0;
    bool precise_wheel() const {return major==2&&(minor>0||patch>=18);}
    bool wheel_position() const {return major==2&&minor>=26;}
};
static_assert(sizeof(Sdl2Version)==3);
inline constexpr int sdl_getevent=2;

}
