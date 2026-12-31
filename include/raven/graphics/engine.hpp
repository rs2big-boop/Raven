#pragma once

#include <cstdint>
#include <string>
#include <optional>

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

struct Vec3 { double x, y, z; };
struct Vec4 { double x, y, z, w; };

struct Camera {
    Vec3 eye{0, 0, -5};
    Vec3 target{0, 0, 0};
    Vec3 up{0, 1, 0};
    double fov_y = 60.0; // degrees
    double near_plane = 0.05;
    double far_plane = 1000.0;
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

// World-space geometry. Screen projection returns (x,y,view-depth), or
// no value when the point is outside the near/far clipping planes.
void set_camera(Handle, const Camera&);
std::optional<Vec3> project3(Handle, Vec3);
void line3(Handle, Vec3, Vec3, Color);
void triangle3(Handle, Vec3, Vec3, Vec3, Color);
Vec3 rotate3(Vec3, int axis, double radians);
Vec4 rotate4(Vec4, int axis_a, int axis_b, double radians);
std::optional<Vec3> project4(Vec4, double distance);
void line4(Handle, Vec4, Vec4, double distance, Color);

} // namespace raven::graphics
