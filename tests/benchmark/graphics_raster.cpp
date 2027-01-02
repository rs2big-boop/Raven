// Compare renderer builds with fixed geometry, identical per-mode framebuffer
// checksums and median timings. Timings are diagnostic, never a CI threshold.
#include "raven/graphics/engine.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <random>
#include <vector>

namespace gfx = raven::graphics;
using Clock = std::chrono::steady_clock;

static std::uint64_t checksum(gfx::Handle canvas, int width, int height) {
    std::uint64_t hash = 1469598103934665603ULL;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const auto p = gfx::get_pixel(canvas, x, y);
            for (auto component : {p.r, p.g, p.b, p.a}) {
                hash ^= component;
                hash *= 1099511628211ULL;
            }
        }
    return hash;
}

int main() {
    constexpr int width = 960, height = 540, frames = 12;
    const auto canvas = gfx::canvas(width, height);
    const auto texture = gfx::canvas(64, 64);
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x)
            gfx::pixel(texture, x, y, {static_cast<std::uint8_t>(x * 4),
                static_cast<std::uint8_t>(y * 4), static_cast<std::uint8_t>(x * y)});

    std::mt19937_64 rng(7284);
    std::uniform_real_distribution<double> position(-1., 1.);
    std::vector<gfx::Vec3> points;
    std::vector<gfx::MeshFace> faces;
    for (std::size_t i = 0; i < 10000; ++i) {
        const double x = position(rng) * 2, y = position(rng) * 1.3, z = position(rng) * .8;
        const auto j = points.size();
        points.insert(points.end(), {{x,y,z}, {x+.009,y,z}, {x,y+.009,z}});
        faces.push_back({{j,j+1,j+2}, {static_cast<std::uint8_t>(i),
            static_cast<std::uint8_t>(i >> 4), 120}});
    }

    const char* names[] = {"small_mesh", "large_solid_triangles", "large_textured_triangles"};
    for (int mode = 0; mode < 3; ++mode) {
        const auto work = [&] {
            for (int frame = 0; frame < frames; ++frame) {
                gfx::clear(canvas, {10,12,14});
                if (mode == 0) {
                    gfx::mesh3(canvas, points, faces);
                    continue;
                }
                for (int k = 0; k < 6; ++k) {
                    const double z = 4 - k * .65;
                    if (mode == 1)
                        gfx::triangle3(canvas, {-5,-4,z}, {5,-4,z}, {0,4,z},
                            {static_cast<std::uint8_t>(k*40), 80, 140});
                    else
                        gfx::textured_triangle3(canvas, texture, {-5,-4,z}, {5,-4,z}, {0,4,z},
                            {0,0}, {1,0}, {.5,1}, {255, static_cast<std::uint8_t>(120+k*20), 200});
                }
            }
        };
        work(); // Warm-up, including depth-buffer allocation.
        std::vector<double> times;
        for (int sample = 0; sample < 7; ++sample) {
            const auto start = Clock::now();
            work();
            times.push_back(std::chrono::duration<double, std::milli>(Clock::now()-start).count());
        }
        std::sort(times.begin(), times.end());
        std::cout << names[mode] << " median_ms=" << times[3] << " min_ms=" << times.front()
                  << " max_ms=" << times.back() << " checksum=" << checksum(canvas, width, height) << '\n';
    }
    gfx::close(texture);
    gfx::close(canvas);
}
