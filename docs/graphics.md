# Raven Graphics 2D (early engine foundation)

Raven Graphics provides an in-process software RGBA framebuffer, drawing
primitives and optional SDL2 window presentation. It is useful for early 2D
games, immediate-mode UI experiments, headless images and rendering tests.
It is not yet a complete game engine: sprites, fonts, sound, layout,
animation/physics, 3D, and editor tooling are future milestones.

## Run

No third-party build dependency is required for the headless engine.

```sh
raven run examples/graphics/render_demo.rvn
# produces raven-scene.ppm
raven --vm examples/graphics/render_demo.rvn
```

For a visible window, install the SDL2 runtime in the normal system loader's
search path (Linux: libSDL2-2.0.so.0; Windows: SDL2.dll; macOS:
libSDL2.dylib or SDL2.framework). To choose an explicit runtime library
path, set `RAVEN_SDL2_LIBRARY`. Raven dynamically loads SDL2; it does not
bundle SDL2 in its release archives. `gfx_available()` checks the library,
not whether an interactive display is available.

```sh
raven run examples/graphics/window_smoke.rvn
raven run examples/graphics/paddle.rvn
raven --vm examples/graphics/button.rvn
raven build examples/graphics/paddle.rvn -o paddle
./paddle
```

The standalone executable uses Raven's built-in interpreter/Corvus runtime.
The optional host C++ AOT backend does not yet expose graphics builtins.
Window calls must run on the main OS thread. The initial implementation
supports one fixed-size window per process and multiple headless canvases.

## Builtins

| Function | Meaning |
| --- | --- |
| `gfx_available()` | SDL2 runtime can be loaded |
| `gfx_canvas(width,height)` | Headless canvas handle |
| `gfx_open(title,width,height)` | Visible SDL2 window handle |
| `gfx_close(handle)` | Release canvas/window resources |
| `gfx_clear(handle,r,g,b)` | Fill framebuffer |
| `gfx_pixel(handle,x,y,r,g,b)` | Set one clipped pixel |
| `gfx_get_pixel(handle,x,y)` | Read RGB array, errors outside canvas |
| `gfx_rect(handle,x,y,width,height,r,g,b)` | Draw solid clipped rectangle |
| `gfx_line(handle,x0,y0,x1,y1,r,g,b)` | Draw clipped integer line |
| `gfx_present(handle)` | Present current frame (headless no-op) |
| `gfx_poll(handle)` | Pump events and return `{quit,mouse_x,mouse_y,mouse_buttons}` |
| `gfx_key(handle,name)` | Is specified SDL2 key held? Poll first. |
| `gfx_save_ppm(handle,path)` | Export deterministic P6 RGB image; obeys filesystem sandbox. |

Coordinates start at the top-left. RGB components are integers 0–255.
Dimensions must be 1–4096; the engine bounds aggregate framebuffer
allocation. Draw calls clip to the framebuffer and closed handles error.
Pixels are currently opaque; alpha blending and image assets are planned.
The renderer tries hardware-accelerated SDL2 presentation with vsync,
then falls back to software presentation. Drawing itself is software.

`stdlib/graphics.rvn` provides convenience wrappers. The examples use
explicit builtins so both the interpreter and Corvus can run them.
