# Raven Graphics (early engine foundation)

Raven Graphics provides an in-process software RGBA framebuffer, drawing
primitives, retained 2D assets and animation, software 3D/4D projection,
and optional SDL2 window presentation. Its companion [retained UI
toolkit](ui.md) supports headless images and native desktop forms.
It is an early engine, not a complete commercial game or application
framework: GPU rasterization, full rigid-body physics, OS accessibility
integration and editor tooling remain future milestones. Optional SDL2
PCM/WAV game effects are covered in the [audio guide](audio.md).

## Run

No third-party build dependency is required for the headless engine.
Runtime release archives include this guide and `examples/graphics` with
their OBJ assets. Extract the archive, then copy the examples into a writable
project directory (preserving their paths). The installed Raven tools can
run them independently of the original checkout. The headless archive
smoke test runs 2D, projected 4D, textured OBJ and collision examples
through the interpreter, serialized bytecode and standalone runtime,
checking that each produces the same image within that platform.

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
not whether an interactive display is available. The interpreter's FFI
sandbox permission is required for both `gfx_available()` and
`gfx_open()` because either can dynamically load native SDL2 code.
Headless drawing does not require that permission. This is a capability
check, not an isolation boundary: graphics handles are process-global,
and untrusted programs should run in separate OS processes with appropriate
resource and filesystem limits.

```sh
raven run examples/graphics/window_smoke.rvn
raven run examples/graphics/paddle.rvn
raven --vm examples/graphics/button.rvn
raven build examples/graphics/paddle.rvn -o paddle
./paddle
```

The standalone executable uses Raven's built-in interpreter/Corvus runtime.
The optional source-built host C++ AOT backend supports the shared graphics
and retained UI subset described [below](#optional-native-c-backend-graphics-and-ui).
It requires the matching Raven C++ core and toolchain; portable standalone
interpreted builds do not require a host compiler.
Window calls must run on the main OS thread. Up to eight fixed-size or
resizable native windows can coexist with headless canvases, subject to the
existing total canvas and pixel limits. Poll each live window independently.
The global SDL2 event queue is routed in order by native window ID: input
and close requests stay with their respective window, global quit and
renderer reset reach every window, and keyboard/mouse held snapshots are
limited to the focused window. Native text input follows the focused
window's enabled setting. Closing one window preserves other windows'
pending events and video resources. A 4,096-event per-window queue bounds
memory; on overflow, the ambiguous queue is discarded, ordered input
reports overflow and active gestures are cancelled. The existing
single-window fast path is preserved until a second window is opened.

Run `raven run examples/graphics/ui_multiwindow.rvn` for linked settings
and preview windows. `gfx_ui_wait` can wake for activity in another
window; follow it with polling the other live windows. Background windows
receive no global held key/button snapshot. These SDL dummy tests do not
establish physical multi-display or IME behavior.

Developers with SDL2 development headers can configure
`-DRAVEN_TEST_SDL2_ABI=ON` and run `ctest --test-dir build -R SDL2HeaderABI`.
This checks the dynamically loaded event ABI against SDL2's actual header
structures and queues synthetic events under the dummy video driver. The
ordinary runtime build still has no SDL2 development-header dependency,
and dummy tests do not validate a visible desktop window or physical input.

If the installed SDL2 provides its separate offscreen video driver, this
small smoke can exercise software presentation, a native resize event and
a one-pixel damage upload without a display server:

```sh
SDL_VIDEODRIVER=offscreen SDL_RENDER_DRIVER=software raven run examples/graphics/offscreen_window_smoke.rvn
```

It reports renderer availability, resized dimensions, uploaded rectangle/
pixel counts and remaining canvases. It is still a virtual video backend,
not physical desktop, GPU-rasterization or input-latency validation.


## Builtins

| Function | Meaning |
| --- | --- |
| `gfx_available()` | SDL2 runtime can be loaded |
| `gfx_canvas(width,height)` | Headless canvas handle |
| `gfx_open(title,width,height)` | Fixed-size visible SDL2 window handle |
| `gfx_open_resizable(title,width,height)` | Resizable SDL2 window handle |
| `gfx_window_set_size(window,width,height)` | Request a new native window size |
| `gfx_close(handle)` | Release canvas/window resources |
| `gfx_clear(handle,r,g,b)` | Fill framebuffer |
| `gfx_pixel(handle,x,y,r,g,b)` | Set one clipped pixel |
| `gfx_get_pixel(handle,x,y)` | Read RGB array, errors outside canvas |
| `gfx_rect(handle,x,y,width,height,r,g,b)` | Draw solid clipped rectangle |
| `gfx_rect_batch(handle,commands)` | Ordered RGBA rectangles, one engine lock, returns visible count |
| `gfx_line(handle,x0,y0,x1,y1,r,g,b)` | Draw clipped integer line |
| `gfx_present(handle)` | Present current frame (headless no-op) |
| `gfx_poll(handle)` | Pump events and return `{quit,exposed,resized,resize_blocked,width,height,mouse_x,mouse_y,mouse_buttons,mouse_pressed,mouse_released,left_press_x,left_press_y,left_release_x,left_release_y,text_events,text_overflow,ui_events,ui_overflow}` |
| `gfx_key(handle,name)` | Is specified SDL2 key held? Poll first. |
| `gfx_save_ppm(handle,path)` | Export deterministic P6 RGB image; obeys filesystem sandbox. |

Coordinates start at the top-left. RGB components are integers 0–255.
Dimensions must be 1–4096; the engine bounds aggregate framebuffer
allocation. Draw calls clip to the framebuffer and closed handles error.
Legacy RGB clears and pixels write opaque colors; RGBA primitives and
source-over sprite compositing are described in the 2D API below.
The renderer tries hardware-accelerated SDL2 presentation with vsync,
then falls back to software presentation. Drawing itself is software.

`stdlib/graphics.rvn` provides convenience wrappers. The examples use
explicit builtins so both the interpreter and Corvus can run them.

## 3D software rendering

Use a look-at camera and depth-tested triangles or line segments. The camera
uses positive view-space z in front of it, right-handed rotations, a vertical
field of view (degrees), and near/far clipping. Triangles are clipped to the
view frustum before rasterization; the depth buffer stores reciprocal view-space
z, so draw order does not change the nearest visible surface. `gfx_clear`
or `gfx_camera` clears the depth buffer. Drawing 2D primitives ignores depth
(use them after 3D geometry for HUD/overlays).

```sh
raven --vm examples/graphics/cube3d.rvn
# outputs raven-cube3d.ppm
raven --vm examples/graphics/cube3d_window.rvn
```

| Function | Meaning |
| --- | --- |
| `gfx_camera(handle,eye,target,up,fov_degrees,near,far)` | Set look-at camera, using 3-number arrays |
| `gfx_camera_ortho(handle,eye,target,up,height,near,far)` | Set parallel look-at projection with vertical world span |
| `gfx_project3(handle,[x,y,z])` | Screen `[x,y,view_z]`, or nil outside depth planes |
| `gfx_unproject3(handle,[screen_x,screen_y,view_z])` | Inverse camera transform to world coordinates, or nil outside depth/world limits |
| `gfx_depth_at(handle,x,y)` | Approximate view-space depth of nearest rasterized 3D/4D surface, or nil for empty/out-of-bounds pixels |
| `gfx_surface_point3(handle,x,y)` | Approximate visible 3D world position at the pixel center, or nil |
| `gfx_surface_point3_batch(handle,pixels)` | Coherent bulk visible surface reconstruction, retaining nil entries |
| `gfx_project3_batch(handle,points)` / `gfx_unproject3_batch(handle,points)` | Bulk 3D camera transforms preserving order and clipped nil slots |
| `gfx_triangle3(handle,a,b,c,r,g,b)` | Depth-tested solid triangle |
| `gfx_line3(handle,a,b,r,g,b)` | Clipped, depth-tested line |
| `gfx_rotate3(point,axis,radians)` | Right-handed rotation about X=0, Y=1, Z=2 |

The perspective camera remains the default. `gfx_camera_ortho` selects
parallel projection: equal world-space x/y extents remain equal on screen
at different view depths. Its vertical world span is finite and in
1e-6..1e12, with the same near/far planes as perspective. Side clipping uses
the camera box, depth is interpolated linearly in view space before
conversion to the reciprocal depth buffer, and texture coordinates are
affine. The 4D projection pipeline also uses the active 3D camera.
Switching either camera clears the depth buffer; calling `gfx_camera`
restores perspective. Try `raven --vm examples/graphics/orthographic_scene.rvn`.

The renderer is a CPU software rasterizer, not a GPU 3D pipeline. It currently
supports solid and textured opaque triangles, flat directional lighting,
and wireframes. Additional mesh formats, shaders, transparency and GPU
acceleration remain future milestones.

### Batch model transforms

`gfx_transform3(vertices,scale,angles,translation)` converts local vertices
to world coordinates, with three-number scale/translation vectors and
[X,Y,Z] rotation angles in radians. Scale first, rotate X then Y then Z,
and finally translate. `gfx_transform4(vertices,scale,angles,translation)`
uses four-number vectors and six angles in [XY,XZ,XW,YZ,YW,ZW] plane order.
Each rotates the lower-index axis toward the higher-index axis for positive
angles. Rotation sine/cosine values are computed once per batch.

The functions return a new array, leaving the original mesh unchanged.
Up to 65,536 vertices are accepted; all coordinates, scale factors, angles,
translations and final coordinates must be finite and within ±1e9. Zero
and negative scale factors are valid. Normals should be recomputed from the
transformed faces for flat lighting. The textured OBJ demo and filled
tesseract demo use these APIs.

### Measuring CPU rendering

Build the optional Release benchmark with `cmake --build build --target graphics_raster`
and run the resulting executable. It reports medians from seven timed samples
of 12 frames each: 10,000 small indexed triangles per frame, six large solid
triangles, and six large textured triangles. Compare checksums between builds
on the same platform before comparing timings. These are headless C++ renderer
measurements, not Raven script or GPU frame-rate measurements.

## 4D geometry and projection

Raven represents a 4D point by `[x,y,z,w]`. Rotate in any of six coordinate
planes (XY, XZ, XW, YZ, YW, ZW), then perspective-project from a viewing
distance along the fourth axis into 3D. The 3D camera renders that projection.
This is mathematical four-dimensional geometry displayed on a normal 2D
screen (not a physical 4D display).

```sh
raven --vm examples/graphics/tesseract4d.rvn
# outputs raven-tesseract4d.ppm
raven --vm examples/graphics/tesseract4d_window.rvn
```

| Function | Meaning |
| --- | --- |
| `gfx_rotate4(point,axisA,axisB,radians)` | Rotate four-number point in a plane, distinct axes 0..3 |
| `gfx_project4(point,distance)` | Perspective 4D→3D projection or nil near/behind the 4D clipping plane |
| `gfx_project4_batch(points,distance)` | Same projection for up to 65,536 points, an ordered array with nil for clipped vertices |
| `gfx_unproject4(projected,w,distance)` | Invert the projection at explicit original w, or nil outside the clip/world limits |
| `gfx_project4_screen_batch(handle,points,distance)` / `gfx_unproject4_screen_batch(handle,points,distance)` | Compose 4D perspective and 3D camera transforms with retained w |
| `gfx_line4(handle,a,b,distance,r,g,b)` | Clip and project a 4D segment, then depth-test it in the 3D camera |

Coordinates and angles must be finite and bounded (±1e9). 4D projection
distance must be in 0.01..1e9. The tesseract examples use 16 vertices and
32 edges. Filled projected surface triangles and indexed meshes are
explained below; [Raven Physics](physics.md) covers four-dimensional
collision queries. True 4D volume rasterization is not implemented. A projected 3D point alone cannot recover its original
fourth coordinate. For an editor working on a known 4D slice, supply its w to
`gfx_unproject4`. The same clipping rule as `gfx_project4` applies. The
batch form preserves original order and absent points, does not mutate input,
and validates all vertices before projecting.

### Genuine three-dimensional cross-sections of a tesseract

`gfx_tesseract_slice4(half_extents,angles,translation,w)` intersects the
rotated and translated solid four-dimensional box with a constant world-w
hyperplane. It returns a map with `vertices` (xyz), `faces` (colored indexed
triangles in the format accepted by `gfx_mesh3` and `gfx_mesh3_create`), and
`facets` (one original cubic-facet ID per triangle; negative/positive
X,Y,Z,W are IDs 0..7). This operation is a section, not a perspective
projection or general 4D volume renderer. Each extent is positive
(1e-6..1e9); largest-to-smallest ratio at most 1e6; angles are in the same
six-plane order as `gfx_transform4`. Boundary sections with real 3D volume
are included; disjoint or lower-dimensional tangent sections produce empty
arrays. Near-degenerate intersections within floating-point tolerance may
also be empty. Coordinates must remain within the usual world bounds.

```raven
let section=gfx_tesseract_slice4([1,1,1,1],[0,0,0.65,0,0.4,0],[0,0,0,0],0);
gfx_mesh3(canvas,section.vertices,section.faces);
```

Run `raven --vm examples/graphics/tesseract_section_preview.rvn` for three
parallel sections of a rotated 4D box rendered on a 3D camera.

## Image assets, sprites and lit textures

`gfx_load_ppm(path)` loads an 8-bit binary P6 RGB image (maxval 255) into
a headless canvas; invalid/truncated images throw. Any existing canvas can
also be used as a sprite or a procedural texture. Release it with
`gfx_close`. Source and destination must be different handles. Reads follow
Raven's existing filesystem-read policy.

| Function | Meaning |
| --- | --- |
| `gfx_blit(dst,src,x,y,opacity)` | Legacy clipped sprite overlay, opaque destination RGB |
| `gfx_copy_region(dst,src,sx,sy,width,height,dx,dy)` | Exact clipped RGBA replacement, overlap-safe including same canvas |
| `gfx_blit_sprites(dst,src,sprites)` | Ordered atlas batch with source-over alpha, nearest scale and optional flips |
| `gfx_blit_sprites_smooth(dst,src,sprites)` | Same batch with opt-in alpha-safe bilinear scaling |
| `gfx_clear_rgba(canvas,r,g,b,a)` | Replace all framebuffer pixels including alpha |
| `gfx_pixel_rgba(canvas,x,y,r,g,b,a)` | Replace one clipped RGBA pixel |
| `gfx_get_pixel_rgba(canvas,x,y)` | Read all four channels |
| `gfx_triangle_tex(dst,texture,a,b,c,uv_a,uv_b,uv_c,r,g,b)` | Opaque textured triangle tinted by RGB |
| `gfx_light3(a,b,c,direction,ambient,r,g,b)` | Lambert-lit RGB array |

Sprite commands are `[sx,sy,sw,sh,x,y,width,height,opacity]` with
optional boolean `flip_x,flip_y`. Each source rectangle must be wholly
inside its atlas. Destination dimensions are 1–4096; positions may be
clipped. Commands draw in supplied order under one renderer lock;
all commands and a bounded total clipped-pixel budget are checked before
any destination modification. At most 65,536 commands or 67,108,864
covered pixels per batch are accepted; split unusually large batches.
Nearest scaling uses exact incremental integer source coordinates.
Straight-alpha composition combines source alpha with opacity and
preserves destination alpha for intermediate canvases. RGB drawing
creates opaque pixels; transparent RGBA canvases can be used as sprites.
PPM remains RGB-only and does not store alpha; visible SDL windows are
not made transparent at the OS level. A successful nonempty batch marks
one bounding damage region for texture upload; fully clipped or
zero-opacity batches do not change the destination revision.

Run `raven --vm examples/graphics/sprite_atlas_preview.rvn` for
scaled, flipped, and overlapping translucent atlas sprites.

Texture UVs are two-number arrays, normalized to [0,1] with (0,0) at the
top-left. Sampling defaults to clamped nearest-neighbor filtering; UVs
interpolate through frustum clipping and are perspective-correct in the
rasterizer. Set `gfx_set_texture_filter(canvas,"smooth")` for Q16 bilinear
RGB sampling at texel centers, or `"nearest"` to restore the default.
`gfx_texture_filter(canvas)` reads the current setting. The destination
setting affects subsequent immediate, indexed, retained and lit textured
draws, without clearing or damaging the canvas or touching its depth
buffer. Both modes treat texture RGB as opaque and ignore texture alpha;
smooth filtering does not provide geometric antialiasing or transparency.
Textured triangles share the depth buffer with solid primitives.

Run `raven examples/graphics/texture_studio.rvn` for an original headless
comparison image (a single 12×12 material on the same textured cube in
two viewports). Set `RAVEN_TEXTURE_STUDIO_WINDOW=1` to enable interactive
rotation and zoom in an SDL window; Arrow keys, R to reset, Esc to exit.
Light direction points from the surface toward the light. The normal is
`cross(b-a,c-a)`, so winding affects illumination; ambient is 0–1.
Degenerate triangles get ambient only. Lighting is flat per face, not
per-pixel; no gamma correction, shadow maps, or physically based materials.

```sh
raven --vm examples/graphics/textured_cube.rvn
# outputs raven-textured-cube.ppm
```

## Bitmap text and immediate-mode UI

| Function | Meaning |
| --- | --- |
| `gfx_text(handle,x,y,string,scale,r,g,b)` | Draw clipped bitmap text |
| `gfx_text_size(string,scale)` | Return [width,height] in layout pixels |
| `gfx_key_pressed(handle,name)` | Non-repeat press since the previous poll |
| `gfx_key_released(handle,name)` | Release since the previous poll |

The original built-in font has all 95 printable ASCII glyphs (5×7, with
6×8 pixel cells), integer scale 1–64, a 65,536-byte input limit,
four-column tab stops, and LF/CRLF/CR line breaks. Empty text measures
[0,0]. Unsupported Unicode scalars draw a question mark; this is not a
Unicode shaping/font engine. Measurement includes the cell spacing.
Text is clipped and drawn as a 2D overlay, ignoring depth.

Call `gfx_poll` once per frame to advance input snapshots. Read
`mouse_pressed` and `mouse_released` bitmasks (left button = bit 0) for
transitions. `gfx_key`, `gfx_key_pressed`, and `gfx_key_released` query
the same poll and do not consume edges. SDL2 queued keyboard and mouse
button transitions are combined with final held-state snapshots, so a
quick press and release may set both edge flags in one poll. Auto-repeat
does not count as a new key press. `mouse_x` and `mouse_y` report the current pointer position.
`left_press_x`/`left_press_y` and `left_release_x`/`left_release_y`
give the position of the last primary-button press and release in that poll.
Use them only when the corresponding edge bit is set; if SDL reports a
transition only through its state snapshot, the current pointer is used.
Buttons hit-test the press location, independently of hover. Multiple
presses in one poll are summarized by the last press; this is not a
complete chronological event stream.
Headless canvases always report no input. For a tiny immediate-mode
button, see the helper in `stdlib/graphics.rvn` and the button example.
The helper can be imported in source-interpreter and portable source-bundle
builds. Raw Corvus bytecode compilation does not resolve source imports;
use low-level builtins directly there. The optional C++ backend supports
a bounded subset of static imports.

```sh
raven --vm examples/graphics/button.rvn
raven --vm examples/graphics/dashboard.rvn
# outputs raven-dashboard.ppm
```

For continuous 2D/3D/4D collision and restitution response, see [Raven Physics](physics.md).

## Indexed meshes and 4D filled surfaces

| Function | Meaning |
| --- | --- |
| `gfx_mesh3(handle,vertices,faces)` | Draw indexed, flat-colored 3D triangles in one batch |
| `gfx_triangle4(handle,a,b,c,distance,r,g,b)` | Clip and project a filled 4D triangle |
| `gfx_mesh4(handle,vertices,faces,distance)` | Draw indexed, flat-colored 4D surface triangles in one batch |

Vertices contain three or four coordinates. Each face row is
`[i,j,k,r,g,b]`, where indices are zero-based into the vertex array.
Meshes are limited to 65,536 vertices and 32,768 triangles per call. All
vertices and indices are validated before drawing. Color, camera, depth
and clipping semantics match individual triangles. Mesh data is supplied
as arrays; the OBJ loader below converts external files to those arrays.

4D surfaces clip against the fourth-coordinate near plane **before**
perspective projection. The resulting polygon (at most four vertices)
is triangulated, frustum-clipped again in 3D, and rendered with the
regular 3D depth buffer. This depicts the projected surfaces of a
four-dimensional object, not full 4D cell visibility or volume rendering.
Overlapping projected faces can obscure each other; wireframes expose
internal structure. Equal projected depth retains the first drawn surface.

```sh
raven --vm examples/graphics/tesseract4d_faces.rvn
# 24 square faces / 48 triangles; side-by-side solid and wireframe PPM
raven --vm examples/graphics/tesseract4d_faces_window.rvn
# arrows rotate in 4D, Space pauses, Escape exits
```

## Wavefront OBJ model assets

`gfx_load_obj(path,r,g,b)` returns `{vertices,faces,uvs,uv_faces}`, ready to pass to
`gfx_mesh3(handle,model.vertices,model.faces)`. RGB is the initial flat
face color; edit the face rows or use `gfx_light3` for per-face lighting.

The bounded geometry-only loader accepts:
- vertex positions `v x y z [w]` (homogeneous w is divided out);
- texture coordinates `vt` (retained per corner), and normal coordinates
  `vn` (indices validated, normals not used by the flat renderer);
- face corners `v`, `v/vt`, `v//vn`, `v/vt/vn`, using OBJ's one-based
  positive indices or negative indices relative to the current arrays;
- simple planar polygons of 3–64 corners, including concave faces,
  triangulated with winding-preserving ear clipping;
- inline comments, CRLF, object/group/smoothing/material metadata.

Invalid indices, self-intersections, degenerate/non-planar polygons and
unsupported records are rejected with line numbers. Triangulate unusually
thin or non-planar faces in your modeling application before exporting.
Only previously declared vertices, texture coordinates and normals may be
referenced. Input is capped at 16 MiB, lines at 16 KiB, vertices/normals/UVs
at 65,536 each and triangles at 32,768. Material definitions and texture
files are **not** opened or interpreted. The loader does not yet support
glTF, animation, curves or automatic OBJ materials.

```sh
# from the repository root
raven --vm examples/graphics/obj_gallery.rvn
# outputs raven-obj-gallery.ppm
```

External OBJ files are ordinary runtime assets, not automatically embedded
in standalone executables. Reads follow Raven's existing filesystem-read
policy; no referenced files are loaded implicitly.

### Retained colored 3D meshes

For geometry drawn repeatedly, upload it once with
`gfx_mesh3_create(vertices,faces)`. The native asset owns an immutable
snapshot: editing the original Raven arrays cannot change it. The
face format is the same as `gfx_mesh3`. Draw with
`gfx_mesh3_draw(canvas,mesh,scale,angles,translation)`, using the same
model transforms as `gfx_transform3`. The renderer validates transformed
coordinates before modifying the target and transforms each shared vertex
to camera space once per draw, in a reusable scratch buffer.

`gfx_mesh3_stats(mesh)` exposes vertex count, face count and reserved asset
storage bytes. `gfx_mesh3_resources()` exposes total retained count,
storage bytes and separate scratch bytes. Face indices are stored in a
compact 16-bit representation. Up to 64 assets and 16 MiB of reserved
asset array storage are permitted per process, under the existing
per-mesh vertex/face limits. Release assets with `gfx_mesh3_close(mesh)`;
closing the last asset releases the shared scratch buffer. Canvas and
mesh handles use distinct IDs. 4D assets share these asset limits.

Textured 3D meshes use `gfx_mesh_tex3_create(vertices,uvs,uv_faces)`
and `gfx_mesh_tex3_draw(canvas,texture,mesh,scale,angles,translation)`.
The model stores independent compact position and UV indices, including
UV seams, but does not own or snapshot the texture canvas: changes
to the texture appear in subsequent draws. Colored and textured assets
share the memory/asset limit and `gfx_mesh3_close` lifecycle. Mesh stats
also expose `uvs` and `textured`. Try
`raven --vm examples/graphics/retained_texture_preview.rvn`.

Try `raven --vm examples/graphics/retained_mesh_preview.rvn` to draw
25 transformed instances of a single native mesh.
For an output-checked script benchmark, run `raven --vm tests/benchmark/retained_mesh.rvn`
and compare the SHA-256 of `mesh-immediate.ppm` and `mesh-retained.ppm`.
It alternates five timing samples of 20 frames using identical geometry;
these are CPU/script timings, not GPU frame rates. The corresponding
`tests/benchmark/retained_texture.rvn` checks textured output in
`texture-immediate.ppm` and `texture-retained.ppm`.

### Textured OBJ meshes

`gfx_mesh_tex3(dst,texture,vertices,uvs,uv_faces)` draws an indexed textured
mesh in one batch through the same depth-tested rasterizer as
`gfx_triangle_tex`: perspective-correct sampling for perspective cameras
and affine sampling for orthographic cameras. A face row has nine components:
`[i,j,k,ui,uj,uk,r,g,b]`. The first three indices reference positions;
the next three reference UVs independently, so texture seams do not need
duplicate 3D positions. The final RGB values tint the texture.

OBJ import preserves each corner's UV during triangulation and converts
the OBJ lower-left UV origin to Raven's upper-left origin (`v -> 1-v`).
A missing UV becomes `-1` in `model.uv_faces`. Textured mesh draws reject
missing or invalid indices before drawing; use the flat `model.faces`
instead for models without full UV coverage. Multiple materials and
automatic MTL/texture file loading are not supported. Supply a texture
canvas or a P6 image loaded with `gfx_load_ppm`.

```sh
# from the repository root
raven --vm examples/graphics/obj_textured.rvn
# outputs raven-textured-obj.ppm
```

## Optional scalable fonts

Raven's built-in ASCII bitmap renderer requires no external font library.
For antialiased scalable glyphs, configure with FreeType 2 development
headers available (`RAVEN_FREETYPE_INCLUDE_DIR` may point at the directory
containing `ft2build.h`). `RAVEN_ENABLE_FREETYPE=OFF` disables this optional
feature. No FreeType library is linked into Raven; it loads a compatible
FreeType 2 runtime only on demand. Install FreeType at runtime, or set
`RAVEN_FREETYPE_LIBRARY` to a full path if ordinary library discovery fails.
Fonts and the external renderer are not bundled; use fonts that you are
authorized to use.

| Function | Description |
| --- | --- |
| `gfx_font_available()` | True if optional font support and the runtime library are available |
| `gfx_font_load(path,pixels)` | Open a scalable Unicode face at 4–128 pixels, returning a font handle |
| `gfx_font_measure(font,text)` | Return [logical advance width,line height,ascender] in pixels |
| `gfx_font_text(canvas,font,x,y,text,r,g,b)` | Blend grayscale coverage into the software canvas, clipped to its bounds |
| `gfx_font_stats(font)` | Glyph count, mask bytes, file bytes, hits, misses, evictions |
| `gfx_font_close(font)` | Release the face, file bytes and glyph cache |

The text API accepts up to 4,096 bytes of valid single-line UTF-8.
The basic `gfx_font_load` API uses Unicode character lookup, scalable outline
rasterization and simple pair kerning in logical left-to-right order. It is **not** a Unicode shaping,
bidirectional layout or font-fallback engine. In particular, Hebrew and
Arabic glyphs may be rasterized, but visual RTL order, joining and compound
graphemes are not yet correct. Unsupported codepoints use the font's missing
glyph; embedded color/bitmap-only fonts are not supported. The optional
library is loaded only after the Raven FFI sandbox permission check.

There are at most 16 live font handles, 16 MiB per input file, 64 MiB of
retained font file bytes globally, 512 cached glyphs and 1 MiB of grayscale
masks per face. Cache entries use least-recently-used eviction. Individual
glyphs are bounded to 512×512. These bounds measure Raven-owned file and mask
storage, not FreeType's internal allocations or whole-process RSS. Use
trusted fonts and keep the external runtime updated.

## Optional bidirectional text shaping

When HarfBuzz and FriBidi development headers are available, Raven also
supports shaped single-line text. Configure `RAVEN_HARFBUZZ_INCLUDE_DIR` and
`RAVEN_FRIBIDI_INCLUDE_DIR` if they are not discovered automatically.
`RAVEN_ENABLE_TEXT_SHAPING=OFF` builds without these extra dependencies.
Both compatible runtimes are loaded on demand, not linked or bundled;
`RAVEN_HARFBUZZ_LIBRARY` and `RAVEN_FRIBIDI_LIBRARY` may override library
discovery. Existing basic fonts and bitmap text work without them.

| Function | Description |
| --- | --- |
| `gfx_font_shaping_available()` | True when FreeType and both optional shaping runtimes are available |
| `gfx_font_load_shaped(path,pixels)` | Load an immutable shaped font handle; uses the same raster/glyph cache as basic fonts |
| `gfx_font_caret(font,text,byte_offset)` | Visual x-position of a logical UTF-8 byte boundary within the line |

A shaped font resolves the paragraph direction and embedding levels with
FriBidi, itemizes by resolved level and Unicode script, and shapes each
visual run with HarfBuzz. Glyph IDs and positions are then rasterized with
FreeType. Arabic contextual forms, Hebrew vowel marks, Latin ligatures,
mixed-direction numbers and mirrored punctuation are supported where the
chosen font contains the glyphs and required shaping tables. Measurement
and painting share the exact shaped layout. The input is limited to 4,096
UTF-8 bytes, 8,192 output glyphs, and bounded coordinates; 64 shaped
layouts and 256 KiB of logical text/placement storage per font face use LRU
eviction. `gfx_font_stats` includes `shaped_runs`, `shape_bytes`,
`shape_hits`, `shape_misses`, and `shape_evictions`. These count Raven's
cached data, not all library or process allocations.

Caret offsets are logical UTF-8 byte positions. Shaped layouts now expose
visual stops at extended grapheme boundaries, including ligature interiors
(using font-authored GDEF carets when usable, otherwise interpolation).
Offsets inside a grapheme snap to the cluster leading edge; direct
`gfx_font_caret` selects leading affinity at ambiguous bidi boundaries,
while retained UI visual arrows preserve affinity. Font fallback, multiline bidi,
IME preedit remains future work. Range selection and explicitly enabled native-poll clipboard shortcuts are supported in retained UI. Retained text fields
separately implement logical Unicode 17 extended-grapheme editing. The basic and shaped handles can
coexist. See `examples/graphics/bidi_preview.rvn` and `bidi_window.rvn`;
set `RAVEN_TEST_FONT` to a font that includes the scripts being displayed.

### Cross-platform package qualification

The package matrix uses a hash-pinned DejaVu Sans 2.37 test fixture and
explicitly selected optional dynamic font/shaping runtimes for the extracted
and installed package tests. On Windows the dynamic x64 vcpkg DLLs are
staged for these test subprocesses only, separately from the static build
headers; on macOS the probes use the host Homebrew dylibs. The package smoke
test runs the mixed-direction form on the chosen runtimes and again with
each optional library deliberately unavailable, without adding the font
or runtime DLLs/dylibs to Raven's distribution. Actual platform qualification
requires the corresponding CI jobs to pass.

### Retained 4D meshes

`gfx_mesh4_create(vertices4,faces)` snapshots the same vertex and colored
triangle arrays accepted by `gfx_mesh4`. Draw multiple instances with
`gfx_mesh4_draw(canvas,mesh,scale4,angles6,translation4,distance)`.
Angles follow the same XY/XZ/XW/YZ/YW/ZW order as `gfx_transform4`.
Each shared vertex is transformed once, then triangles are clipped against
the 4D near-W plane before projection through the active 3D camera
(perspective or orthographic). On dense meshes entirely inside the 4D
near-W plane, the same scratch buffer caches the projected camera-space
vertices, avoiding repeated projections of shared vertices without
additional storage. Meshes that cross the plane retain exact 4D clipping,
and sparse meshes avoid the additional projection pass. The render target
is changed only after all transformed vertices and projection distance are
validated.
`gfx_mesh4_stats(mesh)` returns vertices, faces and storage_bytes;
`gfx_mesh4_close(mesh)` releases it. The last asset of each dimension
releases that dimension's scratch buffer. `gfx_mesh_resources()` (also
available as the original `gfx_mesh3_resources()`) reports total assets
and bytes across colored/textured 3D and colored 4D meshes.
Try `raven --vm examples/graphics/retained_mesh4_preview.rvn`.

### Resizable headless canvases

`gfx_canvas_size(handle)` returns `[width,height]` for either a canvas
or an SDL2 window. `gfx_canvas_resize(canvas,width,height,preserve)`
changes a headless canvas in place; the handle stays valid, dimensions
must be 1–4096, and the global pixel budget still applies. When
`preserve` is true the top-left overlapping pixels are kept and new
pixels are opaque black; otherwise the replacement is entirely black.
A same-size request returns false and changes nothing. A successful
dimension change returns true, releases obsolete depth storage (the
camera parameters are retained), and invalidates cached painting.
Allocate the replacement before dropping the previous buffer; invalid
dimensions or capacity failures leave the canvas unchanged.

`gfx_canvas_resources()` reports live canvas count, reserved color pixel
bytes and reserved depth bytes across the process. These exclude SDL
renderer/texture overhead and transient resize allocations. The logical
global pixel cap remains 32 Mi pixels. For a retained UI, resize the
canvas first, then call `gfx_ui_layout(tree,width,height)` and render.
SDL2 windows reject this headless operation. Fixed-size windows
created with `gfx_open` remain unchanged. Try `raven --vm examples/graphics/ui_resize_preview.rvn`.


### Responsive SDL2 windows

`gfx_open_resizable(title,width,height)` enables native user resizing.
It uses the same native-library permission as `gfx_open`; SDL2 must
provide window-size operations. `gfx_window_set_size(window,width,height)`
requests a size (1–4096 pixels per axis and within the global canvas
budget). This is not a synchronous canvas mutation: the next poll commits
the actual SDL window size, which can differ from the request.

`gfx_poll`, `gfx_ui_poll` and `gfx_ui_wait` include `width`, `height`,
`resized` and `resize_blocked` fields. The dimensions are the current
logical canvas size. Multiple queued size changes are coalesced; a
successful resize clears the old color/depth buffers and makes the next
presentation recreate its streaming texture and upload a complete frame.
If the size exceeds the limit or allocation fails, the old surface stays
valid, `resize_blocked` is true and Raven requests the previous native
size again. A platform may refuse that request; a later poll retries.
A minimized/zero-size native window retains the previous logical size.

For native retained UI, lay out the initial tree, enable ordered input,
then exclusively use `gfx_ui_poll` or `gfx_ui_wait` for that window.
These relayout automatically before dispatching ordered events following
the last size change. Duplicate size events do not discard a valid suffix.
Events before the last geometry change are discarded and pointer capture
is cancelled, preventing an old click from activating a new control.
If SDL reports a different actual size than its events, ambiguous input
is discarded. Legacy aggregate key/button edges and text are cleared on
a geometry-change poll; held-state snapshots remain available.
Games using raw polling should redraw the new canvas; manually managed
UI trees must relayout before dispatching the new geometry. Do not mix raw
polling and native retained-UI polling on a single tree.

Try `raven --vm examples/graphics/ui_responsive_window.rvn`. This is
logical-pixel software rendering; high-DPI rendering is not yet exposed.

### Optional native C++ backend: graphics and UI

Source-built Raven's optional `ravenc -O --c-backend` supports the fixed-arity
headless canvas, raster drawing, projection/mesh, asset loading and
collision builtins through the same native implementations used by
the interpreter and VM. Referenced functions can be assigned to variables
or passed as arguments; generated programs bind only referenced shared
builtins at startup. For example:

```rvn
let canvas = gfx_canvas(20,20);
gfx_clear(canvas,3,5,7);
gfx_rect(canvas,2,3,8,9,60,100,140);
println(gfx_get_pixel(canvas,4,5));
gfx_close(canvas);
```

This optional source-build backend still requires a matching C++ compiler,
Raven core library and headers. Headless retained UI and synthetic input,
including resizable canvases, as well as fixed and responsive SDL2 window
creation, size requests, presentation, keyboard/input events and
bounded retained UI polling/wait, use the same runtime implementations.
The SDL2 runtime is optional and must be present for real windows.
Optional scalable fonts, Unicode shaping, visual caret metrics and retained
UI font binding are also shared with AST/VM. The same optional FreeType,
HarfBuzz and FriBidi availability probes and bitmap fallback apply; no
new mandatory runtime libraries. Clipboard bindings are not part of this
C++ backend capability. Compile trusted source; the optional C++ backend is not a
sandboxed execution environment. Use `-O` to optimize the host C++ output
for release builds; the default unoptimized backend is intended for
development.

### Screen-to-world coordinates

Use `gfx_unproject3` to place a 3D overlay or editor cursor at an explicit
view-space depth in the current perspective or orthographic camera. Screen
coordinates are continuous (not clamped to the viewport), and the y axis
points downward. For triangle samples, `gfx_depth_at` reads the existing
reciprocal float depth buffer; pass `[x+0.5,y+0.5,depth]` to unproject the
pixel center. Values are approximate, and line samples need not lie at the
pixel center. 2D drawing does not erase 3D depth; clearing the canvas,
changing camera or resizing the canvas resets it. Both queries are read-only
and do not allocate a depth buffer.

### Game controllers

Controller input is optional and independent of the window subsystem. Open it
explicitly on Raven's main thread, poll it in the game loop, then close it:
`gfx_gamepads_available()` probes the SDL2 APIs (not attached hardware),
`gfx_gamepads_open()` and `gfx_gamepads_close()` return whether the lifecycle
changed. A poll before open is an error. Native controller operations follow
the existing FFI sandbox policy.

`gfx_gamepads_poll()` returns a map with `pads` and `overflow`. Each pad is
`[id, axes, buttons, pressed, released]` with a stable SDL instance ID
until disconnect. Rows are sorted by ID. The six axes are left X/Y, right X/Y,
left/right trigger; thumbsticks are signed -32768..32767 and triggers are
0..32767. The 15 button bits, numbered from zero, are A, B, X, Y, Back, Guide,
Start, left/right stick, left/right shoulder, D-pad up/down/left/right.
`pressed` and `released` describe edges between snapshots (a complete
press/release between polls is not captured). A new pad reports its held
buttons as pressed; a disconnected pad is absent. Apply a dead zone when
using stick values.

The C++ snapshot uses fixed storage for four controllers and enumerates at
most 128 SDL devices per poll. Overflow means extra mapped controllers or
the bounded controller-only event drain may have a suffix. The poll never
drains keyboard, mouse or window events. Devices without a game-controller
mapping are not opened. See `examples/graphics/gamepad_demo.rvn` for a
simple controller-driven game loop.

### Rotated atlas sprites

`gfx_blit_rotated_sprites(destination,source,commands)` accepts
`[sx,sy,sw,sh,x,y,width,height,opacity,angle]` or the same fields with
`flip_x,flip_y` before the angle. Angles in degrees (finite, magnitude
at most 1e9) rotate clockwise around the destination rectangle center.
The unrotated destination lattice uses the same nearest atlas sampling
as `gfx_blit_sprites`; exact cardinal angles and zero rotation are
deterministic, and arbitrary angles use Q24 inverse raster increments.
Append optional `"nearest"` (default) or `"smooth"` after the angle for
per-command filtering. Smooth samples use the actual inverse subpixel
coordinate, Q16 premultiplied bilinear interpolation clamped to the atlas
rectangle, and straight-alpha source-over. Cardinal equal-size aligned
sprites keep exact nearest results. Filtering improves texture scaling
and rotation, not geometric edge antialiasing.
Source-over preserves intermediate RGBA; validation and the bounded
candidate pixel budget run before drawing. The original compact
axis-aligned batch remains unchanged. Partial presentation uploads use
the bounding rectangle of the actually covered pixels.

### Higher-level helpers

Import `stdlib/graphics` to use `graphics_gamepad_find(snapshot,id)`,
`graphics_gamepad_axis(pad,"left_x",deadzone=0.1)`, and
`graphics_gamepad_button(pad,"a","pressed")`. The axis helper normalizes
negative/positive sticks to [-1,1], triggers to [0,1], and rescales values
above the configurable dead zone; button edges are held, pressed or released.
Names are resolved without allocating a lookup map on every query.

The same module offers `graphics_sprite(src_rect,dst_rect)`,
`graphics_rotated_sprite(src_rect,dst_rect,angle)` and the matching batch
draw helpers, with optional opacity/flip arguments, `graphics_clear_rgba`,
plus `graphics_ui_grid_create` and `graphics_ui_grid_add`. Raw builtins
remain available when an application wants to avoid wrapper overhead.

### Geometric picking for 3D editors and games

`gfx_mesh3_pick(canvas,mesh,[screen_x,screen_y],scale,angles,translation)`
returns `nil` or a map with `face` (zero-based), `depth` (view-space z),
`position` (world x/y/z), `barycentric` (weights for the three face vertices)
and `uv` (interpolated texture coordinates, or nil for a colored mesh).
Pass the same model transform as the retained draw call. Coordinates are
continuous; use `[mouse_x+0.5,mouse_y+0.5]` to query a pixel center. Both
perspective and orthographic cameras use the configured near/far planes;
nearest face wins and exact depth ties preserve face order. Degenerate or
nearly parallel triangles are ignored.

Picking is geometric, not an object ID render buffer. It works before any
draw and does not modify canvas pixels, depth, or the revision. It does not
consider texture transparency or other mesh instances; compare returned
view depths when selecting among several candidates. It reuses the existing
bounded transformed-vertex scratch and scans at most 32768 retained faces.

Dense retained 3D assets (at least 64 vertices and faces) cache a local
bounding box (48 bytes counted in mesh storage). A conservative view-space
bound of its eight transformed corners skips wholly offscreen draws and
ray misses before allocating or transforming shared vertex scratch. Tiny
meshes and uncertain/out-of-range corners use the existing exact path.
This is coarse object-level rejection, not per-triangle BVH or GPU culling.

### Retained flat directional lighting

Use `gfx_mesh3_draw_lit(canvas,mesh,scale,angles,translation,direction,ambient)`
or `gfx_mesh_tex3_draw_lit(canvas,texture,mesh,scale,angles,translation,direction,ambient)`
for Lambert illumination of a retained colored or textured asset. Direction
is a nonzero world-space vector pointing toward the light; ambient is 0..1.
Normals are computed from the transformed face, so non-uniform and mirrored
scales affect orientation correctly, with ambient alone for degenerate
faces. Colors/tints are shaded without changing alpha or retained asset
contents. Ambient 1 takes the original unlit route. This is flat directional
lighting, not smooth vertex normals, shadows, or physically-based shading.
No extra retained per-mesh buffers are allocated; existing view scratch and
coarse culling are reused.

### Lighting retained 4D projections

`gfx_mesh4_draw_lit(canvas,mesh,scale,angles,translation,distance,direction,ambient)`
adds flat Lambert illumination in the projected 3D scene. Direction is a
nonzero 3D world-space vector toward the light, not an intrinsic 4D light.
The six rotation angles and W-projection distance are the same as an unlit
4D retained draw. Faces crossing the W near plane are clipped before
projection and shading, then rasterized into the shared 3D depth buffer.
Dense all-visible faces reuse projected/view vertices in the existing 4D
scratch array, with no additional retained storage. Ambient 1 uses the
original unlit rendering path.

### Ordered retained mesh instances

`gfx_mesh3_draw_batch(canvas,mesh,instances)` and
`gfx_mesh_tex3_draw_batch(canvas,texture,mesh,instances)` draw a shared
immutable 3D mesh repeatedly in command order. Each instance is
`[scale,angles,translation]` with three vectors of three numbers, as for
the individual draw. A nonempty batch takes one graphics lock and marks
the canvas once; the same depth-tested rasterizer preserves draw order.
Dense meshes retain conservative view culling. Empty batches are no-ops;
invalid transforms, malformed rows and oversized batches are rejected
before any canvas change. There are at most 4,096 instances and 4,194,304
instance-times-vertices or instance-times-faces per batch; split larger
workloads. This is CPU-side batching, not GPU hardware instancing.
Try `raven --vm examples/graphics/mesh_instances_preview.rvn`.
The output-checked `tests/benchmark/mesh_instances.rvn` alternates
single and batch command submission on the same geometry. Compare
`single.ppm` and `batch.ppm` before interpreting timing results.

### Ordered retained 4D instances

`gfx_mesh4_draw_batch(canvas,mesh,instances,distance)` shares a retained
4D mesh and W-projection distance across ordered instance transforms.
Each row is `[scale,angles,translation]`: scale and translation are
four-component vectors, angles are six plane rotations in the usual
order. The batch validates all model transforms before modifying the
canvas, uses one lock and one reusable scratch buffer, and preserves
the individual draw's clipping, projection, color and depth ordering.
Empty batches are no-ops. The same 4,096 instance / 4,194,304 work
limits as the 3D batch apply. This is CPU rendering, not a GPU or
intrinsic 4D display. Try `examples/graphics/mesh4_instances_preview.rvn`.

### Geometry input snapshots

Script mesh, transform and instance inputs validate bounded top-level arrays and copy one level at a time under the container lock. Numeric vectors are read under their own lock without heap allocation. Nested arrays may share objects or lock stripes; locks are released before descending. This prevents invalid iterators and inconsistent numeric rows during ordinary synchronized mutations, but does not make a whole multi-row mesh an atomic transaction. Invalid shapes or limits are rejected before any rendering.

### Lit instance batches

`gfx_mesh3_draw_batch_lit(canvas,mesh,instances,light,ambient)`, `gfx_mesh_tex3_draw_batch_lit(canvas,texture,mesh,instances,light,ambient)`, and `gfx_mesh4_draw_batch_lit(canvas,mesh,instances,distance,light,ambient)` share one validated directional light and ambient term across ordered instances. Like individual lit draws, normals follow the transformed geometry; 4D triangles are clipped in W before projection and lit in projected 3D space. Ambient 1 uses the exact unlit batch path. Bounds, validation and scratch buffers are unchanged; no rendering occurs for an invalid batch, and an empty valid batch does not dirty the canvas. See `lit_instances_preview.rvn` and `lit4_instances_preview.rvn`.

### Dense retained 4D visibility

Dense retained 4D meshes cache their immutable local hyperrectangle (64 bytes counted in mesh storage). Each draw checks sixteen model-space corners. A whole instance behind the W clipping plane can be skipped without projection scratch. For fully in-front, well-conditioned bounds, homogeneous 3D frustum plane numerators are evaluated conservatively; only strict separation skips the full vertex/face traversal. Crossing W, grazing cases and hypothetical corners near coordinate limits take the original exact path. Both single and ordered batch draws, including projected lighting, use this rejection; a nonempty culled draw still updates the canvas revision. Use `tests/benchmark/retained4d_cull.rvn` to measure visible and offscreen cases separately.

### Retained triangle wireframes

Use `gfx_mesh3_draw_wireframe(canvas,mesh,scale,angles,translation,r,g,b)` or `gfx_mesh3_draw_batch_wireframe(canvas,mesh,instances,r,g,b)` for colored or textured retained geometry. The 4D equivalents `gfx_mesh4_draw_wireframe(canvas,mesh,scale,angles,translation,distance,r,g,b)` and `gfx_mesh4_draw_batch_wireframe(canvas,mesh,instances,distance,r,g,b)` clip original triangle edges in W before projection. All use a fixed caller-selected color, existing depth-tested line rasterization, a single validated draw plan, reused vertex transforms, dense bounds culling and bounded batch work. They draw every triangle edge in face order (including diagonals and repeated shared edges), not extracted silhouettes or hidden-surface overlays. See `wireframe_preview.rvn`.

### Instance picking

`gfx_mesh3_pick_batch(canvas,mesh,screen,instances)` performs read-only geometric picking across the same ordered retained transforms used for draws. It shares one screen ray, engine lock and vertex scratch; dense bounds can reject instances outside the ray or farther than the current closest hit. The result is nil or a map with zero-based `instance`, `face`, view-space `depth`, world `position`, `barycentric` and optional interpolated `uv`. Equal-depth ties prefer the earlier instance then earlier face. All transforms are validated, even for later or offscreen instances, and the normal retained batch limits apply. No canvas revision or depth/pixels change. This is geometric picking, not a texture-alpha or existing depth-buffer test. See `mesh_pick_batch_preview.rvn`.

### Ordered multi-atlas sprite layers

`gfx_blit_sprite_layers(dst,commands)` accepts `[source,sx,sy,sw,sh,x,y,w,h,opacity]` (optional final two booleans flip X/Y) per command. Different live source canvases may be mixed in one call with exact submission order, straight-alpha compositing, clipping and integer nearest sampling. A common 65,536-command and 64 Mi-pixel covered-area budget spans every source. Every handle and rectangle is validated before target mutation, including invisible and zero-opacity commands; destination aliases are rejected. The raster loop shares the single-atlas sampler, caches consecutive source lookups, and allocates no command plan. Empty/fully clipped batches do not dirty the canvas. A visible batch advances one revision with unioned upload damage. This is CPU-side compositing, not GPU instancing or source ownership. Append an optional `"nearest"` (default) or `"smooth"` filter after opacity or after both flip flags to mix crisply scaled pixel art and premultiplied bilinear images from different atlases in the same ordered, prevalidated batch. Smoothing is clamped to each source rectangle; equal-size draws use the exact nearest path. The same command and covered-area limits apply across both filters.


### Retained 2D tile maps

`gfx_tilemap_create(atlas,tile_width,tile_height,columns,rows,cells)`
stores a flat row-major integer map with up to 1,048,576 cells. Index
0 is the first complete atlas tile and -1 is empty; trailing partial
atlas tiles are ignored. Each retained cell uses four bytes; 32 maps
and 16 MiB of combined cell storage are allowed. The atlas is borrowed:
keep it live at its creation dimensions until the map is no longer used.

`gfx_tilemap_draw(canvas,map,x,y,width,height,opacity)` places the map
at integer screen origin (use a negative origin for camera scrolling),
scales tiles by integer nearest sampling, and visits only visible rows
and columns. It returns the number of nonempty painted cells, preserves
submission ordering/straight alpha, and updates canvas damage once.
`gfx_tilemap_update(map,[[column,row,index],...])` applies up to 65,536
validated ordered changes with duplicate sequential semantics.
`gfx_tilemap_at`, `gfx_tilemap_stats`, `gfx_tilemap_resources` and
`gfx_tilemap_close` expose cell access, storage and explicit cleanup.


`gfx_tilemap_query(map,[x,y,w,h],[origin_x,origin_y],[tile_w,tile_h])`
returns nonempty cells intersecting a half-open integer world rectangle,
as `[column,row,index]` rows in row-major order. Bounding coordinates
are clipped to the retained grid; exact edge contacts do not overlap.
The query requires no live atlas or canvas. It covers up to 65,536
candidate cells and does not change map state. This is a game broadphase
query, not an automatic collision solver: applications select which tile
indices represent solid terrain and resolve motion as needed.


### Retained 2D sprite animation clips

`gfx_animation_create(atlas,frames)` creates an immutable clip from
1..4096 frame records `[sx,sy,width,height,duration_ms]`. Durations are
integers from 1 to 60000 milliseconds. The atlas is borrowed, not owned;
keep its creation dimensions and handle live for drawing. An animation
stores 20 bytes per frame and shares caps of 64 clips / 4 MiB of frame
storage. Multiple players can sample the same clip independently.

`gfx_animation_sample(clip,elapsed_ms,mode)` takes an explicit
nonnegative integer millisecond clock and returns
`[frame,sx,sy,width,height,remaining_ms,finished]`.
The modes are `"loop"`, `"once"` (holds the last frame with finished
true and remaining zero), and `"pingpong"` (reflects through the interior
frames without repeating endpoints). Sampling uses prefix-duration binary
search and does not require a live atlas or advance a global clock.
`gfx_animation_draw_batch(canvas,commands)` accepts
`[clip,elapsed,mode,x,y,w,h,opacity]` with optional two flip flags per
ordered command. All clips/atlases/rectangles and covered area are checked
before drawing; exact nearest sampling, source-over compositing and one
unioned damage revision match sprite batches. Use explicit elapsed time
from a fixed-step simulation for reproducibility. Release clips with
`gfx_animation_close`; `gfx_animation_resources` reports storage.


#### Fixed-step game simulation

`graphics_fixed_step_create(hz,max_steps=8)` creates a caller-owned
simulation clock. Feed integer elapsed milliseconds (from a monotonic clock
or recorded replay) to `graphics_fixed_step_advance(state,elapsed_ms)`.
The result contains `steps`, `dt` in seconds, `alpha` for render
interpolation, and `dropped` whole steps discarded when catch-up exceeds
the configured limit. Apply the returned number of fixed simulation steps
yourself; rendering can occur independently. Integer phase accounting
preserves the 60 Hz cadence without rounding every tick to 16 or 17 ms.
Rates 1..1000 Hz, catch-up 1..64 steps and elapsed 0..86400000 ms are allowed.
Reset the fractional phase with `graphics_fixed_step_reset(state)`.


### Independent 2D camera

`gfx_camera2(canvas,[world_x,world_y],zoom,angle_degrees)` sets an
independent 2D view. The specified world point appears at the viewport center;
zoom is 1e-6..1e6 and positive angles rotate the displayed world clockwise.
`gfx_project2` and `gfx_unproject2` are inverse world/screen transforms
(within floating-point precision), including offscreen coordinates.
`gfx_project2_batch` and `gfx_unproject2_batch` transform up to 65,536
points from one coherent view snapshot, useful for picking, editor guides
and world coordinates. Arithmetic runs after releasing the engine lock. The camera survives canvas resizing and uses the new viewport
center. It does not alter pixels or implicitly transform existing sprite/UI
operations; pass the projected positions to those APIs explicitly.


`gfx_blit_world_sprites(canvas,atlas,commands)` projects a batch through
the destination's Camera2 and uses the exact rotated atlas sampler.
Each command is `[sx,sy,sw,sh,world_cx,world_cy,world_width,world_height,
angle,opacity]` with optional two flips and optional `"nearest"` or
`"smooth"` filter after opacity or both flips. Camera zoom scales sprite size
and the camera's clockwise angle adds to sprite angle. Geometry rounds
to the nearest integer raster dimensions and origin; projected dimensions
over 4096 pixels are rejected, subpixel dimensions rounding to zero are
skipped. Conservative bounds cull offscreen sprites. The first 128
projected candidates use bounded stack storage, with a contiguous spill
only for larger visible batches; offscreen commands do not consume
projection storage. All input is validated before raster mutation and
the existing covered-area budget applies. The result counts projected candidates submitted to the sampler,
not actual nontransparent pixels.


`gfx_tilemap_draw_world(canvas,map,x,y,width,height,opacity)` renders a
retained tile map through Camera2. The integer origin and tile dimensions
(1..4096) describe the map in world units. Inverse nearest sampling uses
the destination pixel center and blends each nonempty cell sample once,
so arbitrary zoom and rotation do not create seams from independently
rounded rectangles. Empty cells remain untouched; the result is the count
of nonempty destination samples (including transparent atlas samples).
Work is bounded by the clipped screen footprint rather than map size; no
per-tile temporary allocations. The ordinary screen-space tile map API
retains its original raster sampling contract.


For an interactive editor or game camera, `gfx_camera2_get(canvas)`
returns a snapshot `[[world_center_x,world_center_y],zoom,angle]`.
`gfx_camera2_pan(canvas,[dx,dy])` moves the content by the given screen
pixel delta, accounting for current zoom and rotation.
`gfx_camera2_adjust_at(canvas,[screen_x,screen_y],zoom,angle)` changes
zoom and rotation around a fixed screen anchor, preserving its world
position within floating-point precision. Both operations validate all
input and the new center before changing state; they neither repaint nor
change a canvas revision.


`phys_sweep_aabb_first(min,max,delta,obstacles)` is a headless 2D/3D/4D
batch query for game-world walls and movement. It returns the same contact
fields as `phys_sweep_aabb` plus zero-based `index` of the earliest
static obstacle, or `nil` if none blocks motion. Obstacles are
`[[min,max],...]` (up to 65536). Equal contact times prefer input order;
all inputs are validated before selection, including obstacles after a
time-zero contact. The algorithm reuses the existing swept-box semantics
without allocating intermediate script maps per obstacle.


### Presentation driver selection and diagnostics

`gfx_open_with_renderer(title,width,height,resizable,mode)` uses the SDL2
presentation renderer mode `auto`, `software`, `accelerated`, or
`accelerated_vsync`. Auto preserves existing accelerated-vsync then
software fallback; explicit modes fail rather than silently selecting a
fallback. This controls presentation, not the software rasterizer.
`gfx_renderer_info(canvas)` reports actual SDL2 name, software,
accelerated, vsync, target-texture flags and max texture dimensions when
SDL2 makes the information available. A headless canvas reports
`window=false,available=false`; an old native API can report
`window=true,available=false`. Do not infer GPU rasterization or real
hardware performance from the presence of an accelerated presentation driver.


Successive partial drawing calls retain up to eight bounded damaged
rectangles before native presentation. Nearby rectangles merge only
when a bounding union costs no more than separate uploads; distant
updates stay separate. Excess fragmentation or high total area falls
back to a full canvas update. `gfx_present_stats(window).last_upload_rectangles`
reports actual texture update calls (0 skipped, 1 full, up to 8 partial).
`last_upload_pixels` counts transferred pixels including overlaps,
not merely the dirty bounding box. The software canvas is still the
authoritative image and failed presentations keep all damage pending.


For retained UIs, opt in with both `gfx_ui_damage(tree,true)` and
`gfx_ui_multi_damage(tree,true)`. Multiple distant invalidated widgets
can be painted as bounded disjoint rectangles under one graphics lock
and one canvas revision. Existing single-region mode remains unchanged.
Excessive fragmentation, viewport changes or external drawing rebuild
the full surface. Paint and upload counters count actual touched regions,
including overlaps, rather than only a combined bounding rectangle.


### Application-owned accessibility metadata

`gfx_ui_accessibility(tree,include_text_values)` returns a bounded read-only
snapshot of visible retained widgets after layout, in stable node order.
Entries include node/parent IDs, semantic role, clipped bounds, enabled,
focusable/focused state, check/range state, and tab index (or -1). A TextField
uses its placeholder as its accessible label and omits the current value
unless the application explicitly requests it; non-text-field labels are
included. Hidden/offscreen widgets are omitted. This is an application-level
foundation for accessible UIs and testing, not integration with native OS
screen readers, UI Automation or AT-SPI.


`gfx_save_png(canvas,path)` exports a standards-compatible lossless
RGBA8 PNG including alpha, with one-row scratch storage and no required
codec library. The output uses stored (uncompressed) DEFLATE, so files
are larger than compressed PNGs. It returns false on a file I/O failure
and follows the sandbox's file-write permission. PPM load/export remain
unchanged; PNG import and adaptive compression are separate future work.


`gfx_load_png(path)` imports bounded, non-interlaced 8-bit PNGs using
optional zlib (uncompress2), grayscale, gray-alpha, RGB, RGBA and 8-bit
indexed palette images including supported tRNS transparency. All
standard scanline filters are supported. Files/chunks/dimensions and
decoded byte counts are bounded, CRCs checked, and invalid inputs create
no canvas. Unsupported higher bit depths/interlacing fail explicitly.
`gfx_png_available()` probes the optional codec; both operations respect
native-library sandbox policy. Export remains dependency-free.


### Complete mini-game example

Run `raven examples/graphics/raven_garden.rvn` with SDL2 for an original
top-down flower-collection game. Arrow keys move, Escape quits. The example
combines a retained world tilemap, sprite atlas, camera, axis-separated
swept-box collision, collection updates and a bounded fixed-step loop.
Set `RAVEN_GARDEN_SMOKE=1` for the deterministic headless playthrough,
or `=2` for a scripted native-window check; both produce a PNG and
complete after 122 ticks with 3 flowers. The smoke test verifies identical
output and image across the interpreter, serialized VM and standalone.

### Nine-slice panels and button images

Import `stdlib/graphics` and call
`graphics_draw_nine_slice(canvas,atlas,[sx,sy,sw,sh],[x,y,w,h],[left,top,right,bottom],opacity=255)`.
It scales a rectangular skin while preserving its corner sizes and stretching
the edges/center. The source must have at least a one-pixel center in each
axis; zero individual borders are allowed. If a destination is smaller than
the two borders, the center collapses and borders shrink proportionally
(the leading border rounds down). Every command is validated before the
single sprite batch mutates the destination. The existing straight-alpha
sprite composition, clipping and nearest-neighbor sampling apply. Source
and destination must be different live canvases. This also supports transparent
skins and is useful for custom resizable UI controls.

### Rounded RGBA rectangle primitive

`gfx_rounded_rect_rgba(canvas,x,y,width,height,radius,r,g,b,a)` and
`graphics_fill_rounded_rect(canvas,x,y,width,height,radius,[r,g,b,a])`
replace pixels inside a rounded rectangle on the active canvas.
Dimensions are 1..4096; radius 0..4096 clamps to half the shorter side.
Corners use an exact integer pixel-center circle test, rather than
antialiasing. Rows are clipped and filled as contiguous spans; offscreen
shapes do not dirty the canvas, and visible shapes advance the revision
once with bounded upload damage. This is RGBA replacement, not
source-over blending; use the result as a sprite for compositing.
Radius zero fills an ordinary RGBA rectangle.

Immediate-mode `gfx_pixel`, `gfx_pixel_rgba`, `gfx_rect` and
`gfx_line` now mark only the clipped written area (lines use a
conservative bounding rectangle), not the full presentation texture.
Multiple disjoint updates can remain disjoint until `gfx_present`.
Fully clipped/empty writes do not change the canvas revision.
`gfx_clear` still changes the entire surface and clears depth.
The retained UI detects external pixel writes through the revision
counter and redraws when needed. No change to raster pixel results.

### Raven Focus: a complete small desktop task-board example

Run `raven run examples/graphics/raven_focus.rvn` with SDL2 to open a
task manager using a persistent retained tree, text entry, checkboxes,
progress, a small reusable row pool, custom colors and event-driven
waiting. Add, finish and remove tasks, then Save or Load local data.
The default path is `raven-focus.focus`; set `RAVEN_FOCUS_FILE` to choose
a different trusted local path. No file is read or written until its
button is activated. The demo reads at most 16 KiB of a regular file, uses a simple bounded line format, and
validates the entire loaded model before replacing the current board.
Save uses same-directory staged replacement (not a power-loss durability guarantee).
Use Escape to close. Task names are 1–128 bytes of text without tabs
or line breaks, and the board supports six tasks.

For a deterministic headless screenshot, set `RAVEN_FOCUS_SMOKE=1`.
Set `RAVEN_FOCUS_SMOKE=2` under the SDL dummy driver for the same scripted
window; these are synthetic events rather than physical input. If an
explicit `RAVEN_FOCUS_FILE` is provided in smoke mode, its contents are
overwritten as a test fixture; choose a temporary path. Smoke verifies
add/check/remove, save/load, invalid-file rollback and resource release.
The example uses exception handling and the source/standalone runtime
rather than serialized bytecode on this graphics-only branch.

Direct `gfx_text` and `gfx_font_text` drawing also uses bounded
presentation damage. Bitmap drawing tracks the clipped ink spans;
optional scalable fonts conservatively include the clipped rectangle
of each glyph that actually writes pixels. Text with no visible ink
does not change the canvas revision. Retained UI rendering continues
using its own damage plan; its inner text raster path does not
perform duplicate damage bookkeeping. This changes transfers,
not glyph pixels or text layout.

`gfx_ellipse_rgba(canvas,x,y,width,height,r,g,b,a)` and
`graphics_fill_ellipse(canvas,x,y,width,height,[r,g,b,a])` fill an
ellipse inside the integer bounding rectangle (equal dimensions give a
circle). Width/height are 1..4096. Exact integer pixel-center tests and
clipped scanline spans avoid per-pixel script calls; visible ink marks
one bounding damage region, empty/clipped writes do not change revision.
Like the rounded rectangle, this replaces RGBA pixels without AA or
source-over blending. Draw into a transparent canvas for reusable sprites.

`gfx_ellipse_aa_rgba(canvas,x,y,width,height,r,g,b,a)` (helper
`graphics_blend_ellipse`) provides deterministic 4x4 subpixel coverage
and straight-alpha source-over blending. It derives four symmetric
integer sample intervals per row; fully covered interior pixels bypass
the boundary coverage calculation. This is a software antialiased
ellipse/circle, not GPU multisampling. Coverage scales the source
alpha, preserving destination alpha when compositing. Zero-alpha and
fully clipped draws do not advance the revision. Dimensions are
1..4096. The non-AA replacement primitive remains unchanged.

`gfx_rounded_rect_aa_rgba(canvas,x,y,width,height,radius,r,g,b,a)`
(helper `graphics_blend_rounded_rect`) uses the same 4x4 sampled
source-over raster path as the antialiased ellipse, with circular
corners. Dimensions are 1..4096 and radius clamps to half the shorter
side. Radius zero blends a regular rectangle. Full interior spans are
fast, only edge pixels need coverage estimation, and zero-alpha or
clipped draws do not dirty the surface. This makes smooth transparent
panel or button skins without changing the existing retained UI style
or non-AA replacement primitives.

`gfx_gradient_rect(canvas,x,y,width,height,[r,g,b,a],[r,g,b,a],vertical)`
(helper `graphics_gradient_rect`, vertical defaults to true) draws
a deterministic straight-RGBA linear gradient and source-over blends
it into the canvas. Dimensions are 1..4096. Endpoints align with
the first and last pixels of the **unclipped** rectangle, so clipping
does not stretch the gradient; a one-pixel axis uses its start color.
Vertical colors are computed once per scanline; horizontal colors
are reused via bounded stack scratch. Transparent/clipped regions
do not change revision. This is a CPU primitive, not a hardware shader.

`gfx_fill_polygon(canvas,[[x,y],...],[r,g,b,a])` (helper
`graphics_fill_polygon`) closes and fills a 2D polygon with the
even-odd rule, including concave or self-intersecting contours. It
accepts 3..1024 integer points, coordinates within ±2^26, and uses
exact pixel-center scanline intersections (left included, right
excluded), source-over alpha and canvas clipping. Horizontal edges
do not count twice; reversing winding does not change coverage.
It is non-antialiased; fully transparent/empty fills leave revision
unchanged. Temporary crossing storage is bounded by the point limit.

`gfx_fill_polygon_aa(canvas,points,rgba)` (helper
`graphics_blend_polygon`) uses 4×4 exact subpixel samples and the
same even-odd and point limits as `gfx_fill_polygon`. Sample coverage
scales source alpha before one source-over blend per covered pixel.
Four scanlines per row use bounded crossing, edge and prefix-difference
scratch, avoiding per-pixel edge testing and supersized framebuffers.
Clipping does not distort coverage; empty/zero rounded-alpha pixels
do not change revision. The primitive remains CPU-rendered.

`gfx_ellipse_outline_aa_rgba(canvas,x,y,w,h,thickness,r,g,b,a)`
and `gfx_rounded_outline_aa_rgba(canvas,x,y,w,h,radius,thickness,r,g,b,a)`
draw 4×4 sample-antialiased inner strokes. Helpers
`graphics_outline_ellipse` and `graphics_outline_rounded_rect`
accept RGBA arrays. Thickness 1..4096 is measured inward from the
original bounds; if it consumes the inner shape, the result is a fill.
Coverage subtracts inner samples before blending once, preserving the
underlying pixels in the hole. Rounded corners clamp radius before
subtracting thickness. Shape clipping does not change original
geometry; fully clear pixels and empty shapes do not update revision.
The scanline skips the full common interior hole.

The compatibility `gfx_poll` snapshot preserves the same 19 named
fields, four-field ordered events (five for wheel) and two-field
text events; event rows now reserve their exact final capacity,
and the owned snapshot text is moved into the script values. Map
iteration order is unspecified. The direct `gfx_ui_poll` route
still avoids constructing this compatibility map.

`gfx_gradient_radial(canvas,x,y,w,h,center_rgba,edge_rgba)`
(helper `graphics_gradient_radial`) paints the inside of an ellipse
with a center-to-edge straight-RGBA radial gradient. Radii are defined
by the original width/height (1..4096), not the clipped area.
Pixel-center distance is rounded to the nearest of 256 radial
positions using exact integer threshold comparisons, then colors
are interpolated and source-over blended. Outside pixels are untouched;
a 1×1 ellipse uses the center color. Scratch is bounded to one
clipped row and 256 color entries. This primitive has a hard
pixel-center ellipse edge; it is not a GPU shader.

### Retained primitive mesh constructors

`gfx_mesh3_box([hx,hy,hz],r,g,b)`,
`gfx_mesh3_sphere(radius,segments,stacks,r,g,b)` and
`gfx_mesh4_tesseract([hx,hy,hz,hw],r,g,b)` create reusable
immutable assets in the normal mesh pool. Helpers of the same
`graphics_` names accept RGB arrays. Extents/radius are positive
finite in 1e-6..1e9. Box: 8 vertices and 12 outward triangles.
Sphere: 3..128 segments, 2..128 stacks, shared pole/ring vertices,
2 + segments×(stacks−1) vertices and 2×segments×(stacks−1) outward
triangles. Tesseract: 16 vertices, its 24 unique square 2-faces
triangulated into 48 faces; this is the 2D-face representation of
a 4D shape, not a volumetric cell renderer. Draw, light, instance,
pick (3D), and close using existing retained mesh API.

`gfx_mesh3_frustum(bottom_radius,top_radius,half_height,segments,r,g,b)`
creates a capped cylinder (equal radii), truncated cone (different
radii), or cone (one zero radius). Positive radii and half-height
must be in 1e-6..1e9; segments 3..128. Both zero radii are rejected.
The closed mesh shares cap rings; all triangles face outward.
`gfx_mesh4_simplex(radius,r,g,b)` generates a regular 4-simplex
(5 vertices, 10 triangular 2-faces), and
`gfx_mesh4_cross_polytope(radius,r,g,b)` generates the regular
16-cell (8 axis vertices, 32 triangular 2-faces), with circumradius
1e-6..1e9. These are retained 4D face meshes, not volumetric
tetrahedral-cell simulation. RGB-array helpers are available.

`gfx_mesh3_torus(major,minor,segments,rings,r,g,b)` constructs
a closed indexed torus with shared seams and outward winding.
Radii are finite positive values at least 1e-6, major > minor,
their sum ≤1e9, and both tessellation counts 3..128. It has
segments×rings vertices and 2×segments×rings triangles.
`gfx_mesh4_duoprism(radius_a,radius_b,sides_a,sides_b,r,g,b)`
creates the Cartesian product of two regular polygons in the
XY and ZW planes. Radii 1e-6..1e9, sides 3..64 each. It has
a×b vertices and 4ab−2(a+b) triangles covering the original
polygon and square 2-faces. These are retained face meshes,
not volumetric cells. RGB-array helpers are available.

`gfx_mesh3_heightfield(columns,rows,spacing,heights,r,g,b)`
creates a retained indexed terrain grid. Columns/rows 2..128,
spacing positive finite 1e-6..1e9 and centered X/Z extents within
±1e9; exactly columns×rows finite height samples within ±1e9,
in row-major Z/X order. The grid has columns×rows shared vertices
and 2×(columns−1)×(rows−1) up-facing triangles with alternating
diagonals. This is an open surface, not a collision volume;
existing mesh lighting, transforms, rendering and picking apply.
Use `graphics_mesh3_heightfield` for RGB-array convenience.

`gfx_mesh3_draw_smooth_lit(canvas,mesh,scale,angles,translation,light,ambient)`
(helper `graphics_mesh3_draw_smooth_lit`) opts a colored retained
3D mesh into area-weighted vertex-normal Lambert/Gouraud shading.
Normals accumulate transformed face cross products at shared indices;
nonuniform and mirrored transforms follow the transformed winding.
Intensity is interpolated perspective-correctly (affinely for
orthographic projection), including clipping. Degenerate vertices
use ambient only. Hard edges require separate vertex indices; this
is not per-pixel Phong lighting or material/texture shading.
Normal scratch is reused by the engine and included in mesh
scratch statistics; the last closed 3D mesh releases it. Ambient
1 follows the exact unlit path. Existing flat lighting is unchanged.
`gfx_mesh3_draw_batch_smooth_lit(canvas,mesh,instances,light,ambient)`
and its stdlib helper draw ordered instances of the same colored mesh
with one validated light, one engine lock and reused transformed vertex
and normal scratch. The batch shares transform validation, work limits,
bounds culling and ambient-one fast path with the flat batch. Each
instance accumulates its own transformed area-weighted normals; order,
winding, clipping and depth match separate smooth draws. Empty valid
batches do not dirty the target.


### Geometry Lab example

Run the nine-shape headless gallery from the repository root:

```sh
raven run examples/graphics/primitive_gallery.rvn
# writes raven-primitive-gallery.ppm (960 × 704)
```

It renders five 3D primitives (box, sphere, frustum, torus and
heightfield) beside projections of four 4D primitives (tesseract,
4-simplex, 16-cell and duoprism). The sphere, torus and heightfield
use opt-in smooth lighting; flat lighting preserves hard edges on
the box and frustum. Each card uses the same reusable tile canvas
and a newly created retained mesh, closed immediately after drawing.
No window, model download, external texture, GPU or optional font
library is required. The packaged CLI checks the image and resource
release across source, serialized VM and standalone executable routes.

### Optional face culling

`gfx_set_backface_culling(canvas,enabled)` changes a per-canvas future
draw setting and returns whether it changed. `gfx_backface_culling(canvas)`
reads it; the default is false (two-sided). This opt-in skips negative
signed screen-area triangles after frustum clipping, before allocating
depth or entering the raster pixel loops. A forward-facing triangle
has positive signed area in the engine's downwards-Y screen coordinates.
It applies to filled 3D and projected 4D triangles, including textured
and smooth-lit draws. Meshes must have intended winding; mirrored
transforms reverse winding, and open/two-sided/4D faces may require
the default mode. Wireframes, 2D drawing and geometric picking are
unchanged. The setting persists across resize and camera changes and
does not modify existing pixels, depth or revision. It is a software
raster optimization, not occlusion culling or GPU acceleration.

### Software triangle-stage profiling

Enable `gfx_triangle_profile_enable(canvas,true)`, render a frame,
and read `gfx_triangle_profile(canvas)`. Its fields are `enabled`,
`submitted` (triangles entering view-space clipping), `frustum_crossing`
(not fully inside the frustum), `fully_clipped` (no resulting triangle),
`projected` (triangles entering projected raster validation, including
fan pieces), `invalid` (degenerate or invalid projected geometry),
`backfaces` (rejected by enabled backface culling), and `rasterized`
(entered raster scanning). Projected = invalid + backfaces + rasterized
until saturation; these count geometry, not drawn/visible pixels.
Coarse object-level culling and 4D W clipping precede this stage,
and 2D primitives and wireframe lines are excluded.
Counters saturate at the maximum exact Raven integer, 2^53−1.
Reset using `gfx_triangle_profile_reset(canvas)` before a measured frame.
Disabling releases the optional counter record; a disabled snapshot has
zero counts. Profile changes do not change canvas pixels, depth, or
revision. No per-pixel counters or allocation when profiling is off.

### Geometric picking for retained 4D surfaces

`gfx_mesh4_pick(canvas,mesh,[x,y],scale,angles,translation,distance)`
and the `graphics_mesh4_pick` helper find the nearest projected triangle
of a retained 4D mesh under continuous screen coordinates. Apply the
same model transform and projection distance as drawing. The result is
nil or a map containing `face` (zero-based original face index),
`depth` (3D view-space depth), `position` (transformed 4D world
coordinates), `projected` (3D world point on the camera ray), and
`barycentric` (three weights for the original 4D triangle).
Homogeneous ray equations solve the original weights before the 4D
perspective divide; testing the near-W half-space directly avoids
ill-conditioned projected fan vertices when a face crosses it.
For dense meshes (at least 64 vertices and 1.5 faces per vertex), ray
terms are computed once per vertex in reusable bounded scratch, rather
than recalculated per adjacent face. The original transformed 4D points
remain available for exact barycentric recovery. Sparse meshes use the
existing direct path. Scratch is included in mesh resource diagnostics
and released when the last retained 4D mesh closes.
Both perspective and orthographic 3D cameras work; nearer faces win,
and exact depth ties favor the earlier face. The hit tests geometry,
not other objects, culling, or the depth buffer. No destination pixels,
depth, or revision change. This is surface picking, not 4D volume
collision detection.

`gfx_mesh4_pick_batch(canvas,mesh,[x,y],instances,distance)` (and the
`graphics_mesh4_pick_batch` wrapper) searches ordered instances of a
retained 4D mesh using the same `[scale,angles,translation]` rows as
drawing. It returns the same geometric hit map with an additional
zero-based `instance` field, or nil. The nearest projected depth wins;
equal depths prefer the earliest instance then face. It reuses one
camera ray/engine lock and existing vertex scratch, and applies the
same 4,096-instance and 4 Mi geometry-work limits as instance draws.
Every instance transform is validated, even when offscreen or after
the nearest hit. It does not consult the existing depth buffer or
mutate the canvas.

Run the deterministic 4D Surface Inspector example to see ordered
picking in an editor-like view:

```sh
raven examples/graphics/mesh4_pick_batch_preview.rvn
```

It draws four transformed instances of one retained tesseract,
selects the nearest overlapping center object, and displays its
original face, 4D W coordinate and view-space depth beside the
projection. It saves `raven-mesh4-pick-batch.ppm` (960×464), releases
the mesh and both canvases, and requires no external assets or
window. The release package tests the example through source,
serialized VM and standalone executable routes.

### Raven Hypermatch: projected 4D picking game

Run `raven examples/graphics/raven_hypermatch.rvn` with SDL2. Click
the projected crystal matching the requested W coordinate; R restarts,
Escape quits. The sample keeps one retained tesseract and three ordered
instances, uses the actual nearest surface pick rather than screen
rectangles, and updates the frame only on state changes. The geometry is
4D surface projection, not true volume rasterization. Set
`RAVEN_HYPERMATCH_SMOKE=1` for a deterministic headless playthrough
including a wrong choice, all three correct picks and resource cleanup.
The package checks identical output through source, VM and standalone
routes.

Frustum-crossing triangles clip through two small stack-resident polygons
before emitting the same ordered triangle fan. In exact arithmetic a
triangle clipped against six planes has at most nine vertices; a vector
spill preserves the ordinary clipping behavior if numerical degeneracy
exceeds the inline capacity. Texture coordinates and smooth-lighting
interpolation remain unchanged. Ordinary fully visible triangles keep
their existing fast path.

### Lighting Studio example

Run `raven examples/graphics/smooth_batch_gallery.rvn` for an
824×474 headless comparison of flat face-normal and area-weighted
smooth vertex-normal lighting using identical retained sphere instances.
The third instance has a mirrored scale; both panels use the same
camera, light, transforms and depth behavior. Set
`RAVEN_SMOOTH_GALLERY_WINDOW=1` to open the SDL2 window: left/right
arrows rotate, Space changes ambient light, R resets, and Escape exits.
The headless package test checks identical images through source, VM
and standalone execution, plus resource cleanup.

`gfx_blit_sprites_smooth(dst,src,sprites)` and
`graphics_draw_sprites_smooth` use the same bounded ordered atlas batch
as the nearest sprite API, but sample fixed-point pixel centers and
interpolate premultiplied color and alpha before source-over compositing.
The destination retains straight RGBA, including on transparent surfaces.
Sampling is clamped to each source rectangle (no neighboring atlas bleed);
flips, clipping, opacity, transaction validation and the shared covered
pixel budget still apply. Exact one-to-one sprites retain the nearest
path. No intermediate texture or per-pixel allocation is needed.

### Raven Fireflies: smooth 2D sprite game

Run `raven examples/graphics/raven_fireflies.rvn` with SDL2. Guide the
moth with the arrow keys, collect three lights, and press R to restart
or Escape to exit. The 60 Hz fixed-step simulation bounds catch-up work;
the game redraws on state changes or re-presents on window exposure.
One tiny procedural RGBA atlas supplies the moth, fireflies and trail;
the ordered smooth sprite batch composites them without intermediate
texture copies. Set `RAVEN_FIREFLIES_SMOKE=1` for a deterministic
headless 200-step completion, with initial/final images and resource
cleanup verified in the installed package.


`gfx_camera_ray3(canvas,[x,y])` returns a world-space ray descriptor with
`origin`, `direction`, `near` and `far`, or nil for offscreen coordinates
or an out-of-range origin. The parameter is 3D view depth, not Euclidean
distance: `origin + direction * depth` (componentwise) gives the same
world point as `gfx_unproject3(canvas,[x,y,depth])` within floating-point
precision, subject to world bounds. Perspective rays start at the
camera eye; orthographic rays start on the view-depth-zero plane.
The direction is deliberately not normalized, so the near/far values
and retained mesh hit depths use the same parameter. The operation is
read-only and does not sample existing depth. Use `[x+0.5,y+0.5]` for
pixel-center rays.


Run `raven examples/graphics/ray_cursor_studio.rvn` for a headless
comparison of two camera rays intersecting one ground-plane cursor.
Both projections use the same world geometry and verify that the
projected target unprojects to the same world intersection. Set
`RAVEN_RAY_STUDIO_WINDOW=1` to move the cursor with the mouse inside
either SDL viewport; R resets the cursor and Esc exits. The example
does geometric ray/plane picking, not physical collision or GPU rendering.


### Visible surface coordinates

`gfx_surface_point3(canvas,x,y)` reads depth and camera state together, then
reconstructs the world point at continuous screen position `[x+0.5,y+0.5]`.
It returns `nil` for empty/out-of-bounds pixels or unrepresentable world
coordinates; it does not change the canvas. This is useful for editor cursor
placement on already-rendered geometry. The depth buffer stores approximate
float reciprocal depth; lines are discrete samples and 4D geometry is returned
in its projected 3D space, not original 4D coordinates. As with
`gfx_depth_at`, 2D overlays leave the stored depth unchanged; clear, camera
changes and resize reset it. For exact mesh-face intersection use the mesh
picking API. The helper `graphics_surface_point3` is available from the
graphics module.


For world-space HUD labels, markers and editor tools, use
`gfx_project3_batch(canvas,points)` and `gfx_unproject3_batch(canvas,points)`
to transform up to 65,536 three-component points at once. Each result matches
the corresponding single-point transform, including `nil` outside depth
planes or unrepresentable inverse world positions. Off-screen finite points
are not automatically clipped horizontally. The camera and dimensions are
captured once for the entire batch; subsequent drawing, camera changes or
resize need not wait for the arithmetic. Results are in input order and do
not change the depth buffer or pixels. Matching `graphics_` wrappers are
available in the graphics module.


`gfx_surface_point3_batch(canvas,[[x,y],...])` samples up to 65,536 pixel
coordinates from a single depth buffer and camera/dimensions snapshot. The
result contains one approximate world point or `nil` per input coordinate.
The same pixel-center, depth precision, 2D overlay and projected 4D limitations
apply as with `gfx_surface_point3`. Depth reads happen together under the
engine lock; inverse projection then runs outside it, without another
full-size depth buffer or any canvas mutation.


The 4D screen batch helpers compose both projections without allocating
an intermediate script point array. Forward results are
`[screen_x,screen_y,view_depth,original_w]`, not 4D coordinates on a
physical screen. Inverse input uses the same four fields, requiring both
view depth and original w; neither can be inferred from a screen pixel.
Each batch captures one coherent perspective or orthographic 3D camera
and dimensions, then transforms up to 65,536 points outside the engine lock.
Both preserve input order, returning `nil` for points clipped by either
depth plane or outside the public 3D/4D world coordinate domain. Finite
offscreen x/y coordinates are permitted. Reuse the same camera and
4D viewing distance to round-trip results within floating-point precision.

Run `raven examples/graphics/coordinate_lab4.rvn` for an original
coordinate lab showing a rotated tesseract, color-coded coordinate
axes, selected vertex's four world components and its screen/depth
position, and an automatically checked round trip of all 16 vertices.
Set `RAVEN_4D_LAB_WINDOW=1` for the SDL viewport; Left/Right rotates,
Up/Down selects a vertex, Esc exits. This is software-rendered geometry
on a 2D screen.


`gfx_rect_batch(canvas,[[x,y,width,height,r,g,b,a],...])` draws up to
65,536 immediate-mode rectangles in input order. Each command uses
integer coordinates, nonnegative dimensions, and RGBA bytes. All geometry
and the visible pixel work budget (64 Mi pixels counting overlaps) are
validated before drawing; a rejected batch changes no pixels. This is
RGBA replacement rather than alpha blending. Clip/empty semantics,
per-visible-write revision and presentation damage match scalar rectangle
drawing. It reuses the existing canvas without allocating intermediate
regions or a temporary frame. Use the `graphics_rect_batch` wrapper for
dashboards, tile-like updates and simple particle rectangles.


`gfx_copy_region(dst,src,sx,sy,width,height,dx,dy)` copies pixel
bytes rather than alpha-compositing. Source and destination clip together
so the original coordinate correspondence is preserved. The operation
supports overlapping regions of the same live canvas (for scrolling,
editing, and backing-store moves) without allocating a temporary image.
Dimensions are nonnegative integers. It returns the number of visible
copied pixels; empty, fully clipped or identical self-copies return zero
without advancing the revision. Other visible copies advance one revision
with clipped upload damage. This is a 2D pixel operation: depth is unchanged.
Use `graphics_copy_region` for the identical module wrapper.
