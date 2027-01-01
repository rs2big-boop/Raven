#pragma once

#include <bitset>
#include <cstdint>
#include <cstddef>

namespace raven::graphics::detail {

// SDL2's public scancode domain is [0,512); index 0 is unknown.
// One snapshot is advanced only by polling, so queries are idempotent.
struct InputTracker {
    static constexpr std::size_t key_count = 512;
    std::bitset<key_count> current, previous, pressed_keys, released_keys;
    std::uint32_t buttons = 0, previous_buttons = 0;
    std::uint32_t pressed_buttons = 0, released_buttons = 0;

    void advance(const std::uint8_t* keys, int count, std::uint32_t mouse) {
        previous = current;
        current.reset();
        for (std::size_t i=1; keys && i<key_count && static_cast<int>(i)<count; ++i)
            current[i] = keys[i] != 0;
        previous_buttons = buttons;
        buttons = mouse;
        pressed_keys = current & ~previous;
        released_keys = previous & ~current;
        pressed_buttons = buttons & ~previous_buttons;
        released_buttons = previous_buttons & ~buttons;
    }
    // SDL state snapshots give final held state; queued events preserve
    // short taps and clicks entirely between consecutive polls.
    void key_event(int code,bool down,bool repeat=false) {
        if (!valid(code)) return;
        if (down && !repeat) pressed_keys.set(static_cast<std::size_t>(code));
        if (!down) released_keys.set(static_cast<std::size_t>(code));
    }
    void button_event(unsigned button,bool down) {
        if (button==0 || button>32) return;
        const auto mask=std::uint32_t{1}<<(button-1);
        if (down) pressed_buttons|=mask;
        else released_buttons|=mask;
    }
    static bool valid(int code) { return code > 0 && static_cast<std::size_t>(code)<key_count; }
    bool down(int code) const { return valid(code) && current[code]; }
    bool pressed(int code) const { return valid(code) && pressed_keys[code]; }
    bool released(int code) const { return valid(code) && released_keys[code]; }
    std::uint32_t mouse_pressed() const { return pressed_buttons; }
    std::uint32_t mouse_released() const { return released_buttons; }
};

}
