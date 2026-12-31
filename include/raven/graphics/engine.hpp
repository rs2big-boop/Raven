#pragma once

#include <cstdint>
#include <string>

namespace raven::graphics {

using Handle = std::uint32_t;

struct Color {
    std::uint8_t r, g, b, a{255};
    bool operator==(const Color&) const = default;
};

struct Input {
    bool quit = false;
    int mouse_x = 0, mouse_y = 0;
    std::uint32_t mouse_buttons = 0;
};

// The software canvas is always available. Window presentation dynamically
// loads SDL2, so headless programs have no graphics-library dependency.
bool window_available();
Handle canvas(int width, int height);
Handle open_window(const std::string& title, int width, int height);
void close(Handle);
void clear(Handle, Color);
void pixel(Handle, int x, int y, Color);
Color get_pixel(Handle, int x, int y);
void rectangle(Handle, int x, int y, int width, int height, Color);
void line(Handle, int x0, int y0, int x1, int y1, Color);
void present(Handle);
Input poll(Handle);
bool key_down(Handle, const std::string& name);
bool save_ppm(Handle, const std::string& path);

} // namespace raven::graphics
