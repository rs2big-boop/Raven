#pragma once

#include <bitset>
#include <cstdint>
#include <cstddef>

namespace raven::graphics::detail {

// SDL2's public scancode domain is [0,512); index 0 is unknown.
// One snapshot is advanced only by polling, so queries are idempotent.
struct InputTracker {
    static constexpr std::size_t key_count = 512;
    std::bitset<key_count> current, previous;
    std::uint32_t buttons = 0, previous_buttons = 0;

    void advance(const std::uint8_t* keys, int count, std::uint32_t mouse) {
        previous = current;
        current.reset();
        for (std::size_t i=1; keys && i<key_count && static_cast<int>(i)<count; ++i)
            current[i] = keys[i] != 0;
        previous_buttons = buttons;
        buttons = mouse;
    }
    static bool valid(int code) { return code > 0 && static_cast<std::size_t>(code)<key_count; }
    bool down(int code) const { return valid(code) && current[code]; }
    bool pressed(int code) const { return down(code) && !previous[code]; }
    bool released(int code) const { return valid(code) && !current[code] && previous[code]; }
    std::uint32_t mouse_pressed() const { return buttons & ~previous_buttons; }
    std::uint32_t mouse_released() const { return previous_buttons & ~buttons; }
};

}
