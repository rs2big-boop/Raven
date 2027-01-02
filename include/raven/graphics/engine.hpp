#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <optional>
#include <span>
#include <array>
#include <cstddef>
#include <vector>
#include <utility>
#include "raven/graphics/font.hpp"

namespace raven::graphics {

using Handle = std::uint32_t;

struct Color {
    std::uint8_t r, g, b, a{255};
    bool operator==(const Color&) const = default;
};

enum class EditAction { Insert, Backspace, Delete, Left, Right, Home, End, VisualLeft, VisualRight, SelectLeft, SelectRight, SelectVisualLeft, SelectVisualRight, SelectHome, SelectEnd, SelectAll };
struct TextEdit { EditAction action; std::string text; };
inline constexpr std::size_t max_text_events=128;
// IDs 0..6 align with logical EditAction, 7..10 focus/activation, 11..12 physical arrows.
enum class UiAction { Insert=0, Backspace, Delete, Left, Right, Home, End,
                      Press, TabForward, TabBackward, Activate, VisualLeft, VisualRight, SelectLeft, SelectRight, SelectVisualLeft, SelectVisualRight, SelectHome, SelectEnd, SelectAll, PointerMove, PointerRelease, PointerCancel, Copy, Cut, Paste, Wheel,
                      RangeDecrease, RangeIncrease, RangePageDecrease, RangePageIncrease, RangeMinimum, RangeMaximum };
inline constexpr int max_ui_scroll_delta=4096;
// Delta fits the old alignment padding on common 64-bit targets. The
// constructor preserves the original action/x/y/text call convention.
struct UiInputEvent {
    UiAction action=UiAction::Insert;
    int x=0,y=0,delta=0;
    std::string text{};
    UiInputEvent()=default;
    UiInputEvent(UiAction a,int px=0,int py=0,std::string t={},int scroll_delta=0):
        action(a),x(px),y(py),delta(scroll_delta),text(std::move(t)){}
};
inline constexpr std::size_t max_ui_events=256;
// Native windows share the existing 64-canvas / pixel budget. Window event
// routing retains a bounded per-window queue; overflow is explicit.
inline constexpr std::size_t max_graphics_windows=8;
inline constexpr std::size_t max_pending_window_events=4096;
struct Input {
    bool quit = false;
    bool exposed = false; // native UI window needs presentation
    bool resized=false,resize_blocked=false;
    int width=0,height=0; // logical canvas after this poll
    int mouse_x = 0, mouse_y = 0;
    std::uint32_t mouse_buttons = 0;
    std::uint32_t mouse_pressed = 0, mouse_released = 0;
    // Most recent primary-button press/release in this poll. If an edge
    // is inferred only from the state snapshot, use the sampled position.
    int left_press_x = 0, left_press_y = 0;
    int left_release_x = 0, left_release_y = 0;
    std::vector<TextEdit> text_events;
    bool text_overflow=false;
    std::vector<UiInputEvent> ui_events;
    bool ui_overflow=false;
};

struct Vec2 { double x, y; };
struct Vec3 { double x, y, z; };
struct Vec4 { double x, y, z, w; };
struct MeshFace { std::array<std::size_t,3> indices; Color color; };
struct TexturedMeshFace { std::array<std::size_t,3> indices, uv_indices; Color tint; };
inline constexpr std::size_t missing_uv=static_cast<std::size_t>(-1);
inline constexpr std::size_t max_mesh_vertices=65536;
inline constexpr std::size_t max_mesh_faces=32768;
inline constexpr std::size_t max_retained_meshes=64;
inline constexpr std::size_t max_retained_mesh_bytes=16u*1024u*1024u;

// Separate 2D camera; positive angle rotates the displayed world clockwise.
struct Camera2 {Vec2 center{0,0};double zoom=1.0,angle_degrees=0.0;};
struct Camera {
    Vec3 eye{0, 0, -5};
    Vec3 target{0, 0, 0};
    Vec3 up{0, 1, 0};
    double fov_y = 60.0; // degrees
    double near_plane = 0.05;
    double far_plane = 1000.0;
    // 0 preserves perspective; a positive height selects parallel projection.
    double orthographic_height = 0.0;
};

// The software canvas is always available. Window presentation dynamically
// loads SDL2, so headless programs have no graphics-library dependency.
bool window_available();
// Explicit, optional game-controller polling. No SDL dependency for
// headless drawing, no device enumeration until opened on the main thread.
inline constexpr std::size_t max_gamepads=4,gamepad_axes=6,gamepad_buttons=15;
struct GamepadState {
    std::int32_t id=-1;
    std::array<std::int16_t,gamepad_axes> axes{};
    std::uint32_t buttons=0,pressed=0,released=0;
};
struct GamepadSnapshot {
    std::array<GamepadState,max_gamepads> pads{};
    std::size_t count=0;
    bool overflow=false; // extra devices or leftover controller events
};
bool gamepads_available();
bool gamepads_open();
bool gamepads_close();
GamepadSnapshot gamepads_poll();
Handle canvas(int width, int height);
struct CanvasSize {int width,height;};
CanvasSize canvas_size(Handle);
std::uint64_t canvas_revision(Handle);
// Headless surfaces only. Preserve the top-left overlap optionally; new
// pixels are opaque black and dimension changes discard the depth buffer.
bool resize_canvas(Handle,int width,int height,bool preserve);
struct CanvasResources {std::size_t count,pixel_bytes,depth_bytes;};
CanvasResources canvas_resources();
enum class RendererMode {Automatic,Software,Accelerated,AcceleratedVsync};
Handle open_window(const std::string& title, int width, int height, bool resizable=false);
Handle open_window(const std::string& title, int width, int height, bool resizable,RendererMode mode);
// Actual SDL2 presentation driver flags, not the CPU rasterizer's capabilities.
struct RendererInfo {bool window=false,available=false,software=false,accelerated=false,vsync=false,target_texture=false;std::string name;int max_texture_width=0,max_texture_height=0;};
RendererInfo renderer_info(Handle);
// Request native size; poll commits the authoritative drawable extent.
void request_window_size(Handle,int width,int height);
void close(Handle);
void clear(Handle, Color);
void pixel(Handle, int x, int y, Color);
Color get_pixel(Handle, int x, int y);
void rectangle(Handle, int x, int y, int width, int height, Color);
// Ordered RGBA replacement rectangles, validated before any pixel writes.
struct RectangleCommand {int x,y,width,height;Color color;};
inline constexpr std::size_t max_rectangle_commands=65536;
inline constexpr std::uint64_t max_rectangle_batch_pixels=64ull*1024*1024;
std::size_t rectangle_batch(Handle,std::span<const RectangleCommand>);
// Pixel-center rounded rectangle. Replace RGBA pixels, preserving alpha.
void rounded_rectangle(Handle,int x,int y,int width,int height,int radius,Color);
// Filled ellipse in its width/height bounding rectangle, exact pixel centers.
void ellipse(Handle,int x,int y,int width,int height,Color);
// Deterministic 4x4 sampled ellipse, straight-alpha source-over.
void ellipse_aa(Handle,int x,int y,int width,int height,Color);
void rounded_rectangle_aa(Handle,int x,int y,int width,int height,int radius,Color);
void ellipse_outline_aa(Handle,int x,int y,int width,int height,int thickness,Color);
void rounded_outline_aa(Handle,int x,int y,int width,int height,int radius,int thickness,Color);
// Straight-RGBA linear gradient, source-over. The axis endpoints align
// with the first/last pixels of the unclipped rectangle.
void gradient_rectangle(Handle,int x,int y,int width,int height,Color start,Color end,bool vertical);
// Elliptical radial gradient: 256 exact quantized radial positions.
void gradient_radial(Handle,int x,int y,int width,int height,Color center,Color edge);
struct PolygonPoint {int x,y;};
inline constexpr std::size_t max_polygon_points=1024;
inline constexpr int max_polygon_coordinate=1<<26;
// Closed even-odd polygon, filled at pixel centers with half-open edges.
void fill_polygon(Handle,std::span<const PolygonPoint>,Color);
// 4x4 exact sample coverage with straight-alpha source-over.
void fill_polygon_aa(Handle,std::span<const PolygonPoint>,Color);
void line(Handle, int x0, int y0, int x1, int y1, Color);
void present(Handle);
struct PresentStats {std::uint64_t frames,full_uploads,partial_uploads,skipped_uploads,uploaded_pixels,last_upload_pixels,last_upload_rectangles;};
PresentStats present_stats(Handle);
Input poll(Handle);
// Ordered-only native route; validates window dimensions before consuming input.
Input poll_ui(Handle,int width,int height);
void wait_ui_event(Handle,int width,int height,int timeout_ms);
void text_input(Handle,bool enabled);
void ordered_ui_input(Handle,bool enabled);
void ordered_wheel_input(Handle,bool enabled); // opt-in ordered vertical wheel pixels
void ordered_drag_input(Handle,bool enabled); // opt-in motion/release/cancel events
bool ordered_clipboard_input(Handle,bool enabled); // native UI poll only, false if unavailable
// Explicitly enabled window, application text fields only. No generic Raven clipboard getter.
bool ui_clipboard_write(Handle,std::string_view);
std::optional<std::string> ui_clipboard_read(Handle);
bool key_down(Handle, const std::string& name);
bool key_pressed(Handle, const std::string& name);
bool key_released(Handle, const std::string& name);
struct TextSize { int width, height; };
TextSize text_size(std::string_view text, int scale);
void text(Handle, int x, int y, std::string_view text, int scale, Color);
void font_text(Handle,font::Handle,int x,int y,std::string_view,Color);

enum class UiRangeKind : std::uint8_t { None, Slider, Progress, SpinBox };
inline int ui_spin_button_width(int width,int height){
    if(width<9||height<9)return 0;
    const int w=width/3<24?width/3:24;
    return w<height-2?w:height-2;
}
struct UiRangeTrack {int x,width;};
inline UiRangeTrack ui_range_track(int x,int width){
    if(width<=0)return {x,0};
    const int half=(width-1)/2,padding=half<8?half:8;
    return {x+padding,width-2*padding};
}
inline constexpr int ui_range_max=1000;
enum class UiTextAlign : std::uint8_t {
    Left, Center, Right,
    // Internal paint modes for explicit multiline paragraphs; these fit
    // the existing three-bit UiPaint alignment field without growth.
    ParagraphLeft, ParagraphCenter, ParagraphRight
};
// Single-lock software UI paint batch. Text is clipped to each widget.
struct UiPaint {
    int x,y,width,height;
    Color background,foreground,accent;
    std::string_view text;
    bool fill,focus,checkbox,checked;
    int caret=-1; // fixed-cell column or font pixel offset; -1 for no caret
    font::Handle font=0;
    int text_scroll=0;
    std::uint16_t selection_begin=0,selection_end=0; // relative to text
    std::uint16_t range_value=0; // paragraph paint: 1 enables soft wrapping
    UiRangeKind range_kind=UiRangeKind::None;
    // Share the last byte for paint commands on common 64-bit ABIs.
    bool range_enabled:1=true;
    UiTextAlign text_align:3=UiTextAlign::Left;
    bool radio:1=false;
    bool tab:1=false;
    bool disclosure:1=false;
    bool switch_control:1=false;
};
std::uint64_t validate_ui_canvas(Handle,int width,int height);
struct UiDamage {int x,y,width,height;};
enum class UiImageFit : std::uint8_t { Contain, Stretch, ContainSmooth, StretchSmooth };
struct UiImageRegion {
    int x=0,y=0,width=0,height=0; // all zero selects the full source
    bool operator==(const UiImageRegion&) const = default;
};
std::uint64_t validate_ui_image_source(Handle,UiImageRegion);

// Optional sparse image commands, ordered by their UiPaint index. The
// renderer records the source revision under the same lock as the blit.
struct UiImagePaint {
    std::size_t command;
    Handle source;
    UiImageFit fit=UiImageFit::Contain;
    std::uint8_t opacity=255;
    std::uint32_t tag=0; // retained UI's opaque state slot
    std::uint64_t revision=0;
    UiImageRegion region{};
};
// Optional sparse background shapes, ordered by UiPaint index.
struct UiRoundedPaint {std::size_t command;std::uint8_t radius;std::uint8_t border_width=0;Color border{};};
// Bulk source-revision query under one engine lock; paint fields are ignored.
void query_ui_image_revisions(std::span<UiImagePaint>);
// Upper bound for raw off-screen geometry in explicitly clipped paint batches.
inline constexpr int max_ui_geometry=1<<28;
// Returns the new canvas revision, or nullopt if an expected revision changed
// before a partial repaint (no pixels are modified).
std::optional<std::uint64_t> paint_ui(Handle,int width,int height,Color background,int scale,std::span<const UiPaint>,
              std::optional<UiDamage> damage=std::nullopt,std::optional<std::uint64_t> expected=std::nullopt,
              std::span<const UiDamage> clips={},std::span<UiImagePaint> images={},std::span<const UiRoundedPaint> rounded={});
// Multi-region partial UI paint under one canvas lock and one revision.
std::optional<std::uint64_t> paint_ui_regions(Handle,int width,int height,Color background,int scale,std::span<const UiPaint>,
              std::span<const UiDamage> regions,std::uint64_t expected,std::span<const UiDamage> clips={},std::span<UiImagePaint> images={},std::span<const UiRoundedPaint> rounded={});


bool save_ppm(Handle, const std::string& path);
// Lossless RGBA PNG export, streaming stored DEFLATE (no external codec).
bool save_png(Handle,const std::string& path);
// Optional zlib-backed non-interlaced PNG loading (8-bit samples).
bool png_available();
Handle load_png(const std::string& path);
// P6 RGB images are ordinary headless canvases and share canvas limits.
Handle load_ppm(const std::string& path);
void blit(Handle destination, Handle source, int x, int y, std::uint8_t opacity);
// Exact RGBA copy, clips both source and destination, supports overlap.
// Returns visible copied pixels; identical self-copy is a no-op.
std::size_t copy_region(Handle destination,Handle source,int sx,int sy,int width,int height,int dx,int dy);
// Ordered sprite-atlas drawing. Source rectangles must be inside their
// canvas; destination rectangles may be clipped. Nearest-neighbor scale,
// flips and straight-alpha source-over. Distinct source/destination.
struct Sprite {
    int sx,sy,sw,sh,x,y,width,height;
    std::uint8_t opacity=255;
    bool flip_x=false,flip_y=false;
};
inline constexpr std::size_t max_sprite_commands=65536;
inline constexpr std::uint64_t max_sprite_batch_pixels=64ull*1024*1024;
void blit_sprites(Handle destination,Handle source,std::span<const Sprite>);
// Opt-in pixel-center bilinear scaling with premultiplied filtering.
void blit_sprites_smooth(Handle destination,Handle source,std::span<const Sprite>);
// Ordered sprite commands from different source atlases. Validation and
// pixel budget cover the whole batch, including invisible commands.
// Per-command filter keeps pixel art and smooth images in one ordered batch.
struct SourcedSprite {Handle source;Sprite sprite;bool smooth=false;};
void blit_sprite_layers(Handle destination,std::span<const SourcedSprite>);
// Separate rotated batch leaves the compact axis-aligned Sprite unchanged.
// Positive degrees turn clockwise in screen coordinates about the center.
struct RotatedSprite {Sprite sprite;double degrees=0;bool smooth=false;};
void blit_rotated_sprites(Handle destination,Handle source,std::span<const RotatedSprite>);
// A world-space center/size and clockwise angle, projected by the
// destination's independent Camera2. Raster dimensions round to pixels.
struct WorldSprite {
    int sx,sy,sw,sh;
    Vec2 center;
    double width,height,degrees;
    std::uint8_t opacity=255;
    bool flip_x=false,flip_y=false;
    bool smooth=false;
};
std::size_t blit_world_sprites(Handle destination,Handle source,std::span<const WorldSprite>);

// Retained compact rectangular tile map: indices are row-major atlas cells,
// -1 denotes empty. The caller owns the borrowed atlas canvas.
inline constexpr std::size_t max_tilemap_cells=1024u*1024u;
inline constexpr std::size_t max_tilemap_total_bytes=16u*1024u*1024u;
inline constexpr std::size_t max_tilemaps=32;
inline constexpr std::size_t max_tilemap_updates=65536;
Handle create_tilemap(Handle atlas,int tile_width,int tile_height,int columns,int rows,
                      std::span<const std::int32_t> tiles);
struct TileUpdate {int column,row;std::int32_t tile;};
std::size_t update_tilemap(Handle,std::span<const TileUpdate>);
std::int32_t tilemap_at(Handle,int column,int row);
// Broadphase query for a half-open integer world rectangle. Empty cells
// are omitted and returned in row-major order; no live atlas is required.
inline constexpr std::size_t max_tilemap_query_cells=65536;
struct TileHit {int column,row;std::int32_t tile;};
std::vector<TileHit> query_tilemap(Handle,int x,int y,int width,int height,
                                 int origin_x,int origin_y,int tile_width,int tile_height);
struct TileMapStats {int columns,rows;std::size_t storage_bytes;};
TileMapStats tilemap_stats(Handle);
struct TileMapResourceStats {std::size_t count,storage_bytes;};
TileMapResourceStats tilemap_resources();
// Integer nearest sampling and clipped visible rows only; source atlas
// must still have its creation dimensions. Returns drawn nonempty cells.
std::size_t draw_tilemap(Handle destination,Handle map,int x,int y,int width,int height,std::uint8_t opacity=255);
// Inverse-camera, pixel-center sampling of a retained world-space tile map.
std::size_t draw_world_tilemap(Handle destination,Handle map,int x,int y,int width,int height,std::uint8_t opacity=255);
void close_tilemap(Handle);

// Retained immutable atlas animation, sampled by explicit elapsed integer
// milliseconds. Players keep their own clock, without engine-side mutation.
inline constexpr std::size_t max_animation_frames=4096;
inline constexpr std::size_t max_animations=64;
inline constexpr std::size_t max_animation_bytes=4u*1024u*1024u;
struct AnimationFrame {int x,y,width,height,duration_ms;};
enum class AnimationMode {Loop,Once,PingPong};
struct AnimationSample {
    std::size_t frame;
    int x,y,width,height;
    std::uint32_t remaining_ms;
    bool finished;
};
Handle create_animation(Handle atlas,std::span<const AnimationFrame> frames);
AnimationSample sample_animation(Handle,std::uint64_t elapsed_ms,AnimationMode);
struct AnimationDraw {
    Handle animation;
    std::uint64_t elapsed_ms;
    AnimationMode mode;
    int x,y,width,height;
    std::uint8_t opacity=255;
    bool flip_x=false,flip_y=false;
};
// All clips, borrowed atlases, frames, destination rectangles and total
// covered area validated before mutation. Returns painted sprite count.
std::size_t draw_animations(Handle destination,std::span<const AnimationDraw>);
struct AnimationResources {std::size_t count,storage_bytes;};
AnimationResources animation_resources();
void close_animation(Handle);




// World-space geometry. Screen projection returns (x,y,view-depth), or
// no value when the point is outside the near/far clipping planes.
void set_camera(Handle, const Camera&);
// Optional forward-facing projected triangle rasterization. Default off;
// setting this does not clear or damage the framebuffer/depth buffer.
bool set_backface_culling(Handle,bool enabled); // returns whether changed
bool backface_culling(Handle);
// Surface texture sampling only. Opaque RGB/depth semantics are unchanged.
bool set_texture_smoothing(Handle,bool enabled);
bool texture_smoothing(Handle);
// Opt-in software triangle-stage counters (no per-pixel instrumentation).
struct TriangleProfileStats {
    bool enabled=false;
    std::uint64_t submitted=0,frustum_crossing=0,fully_clipped=0,projected=0,invalid=0,backfaces=0,rasterized=0;
};
bool set_triangle_profiling(Handle,bool enabled); // disabling releases counters
TriangleProfileStats triangle_profile(Handle);
bool reset_triangle_profile(Handle); // false if disabled
inline constexpr std::size_t max_camera2_points=65536;
void set_camera2(Handle,const Camera2&);
Camera2 camera2(Handle);
// Screen-pixel drag moves world content along delta. Anchored changes keep
// the world point below the given screen position fixed (within FP precision).
void pan_camera2(Handle,Vec2 screen_delta);
void adjust_camera2_at(Handle,Vec2 anchor,double zoom,double angle_degrees);
Vec2 project2(Handle,Vec2 world);
Vec2 unproject2(Handle,Vec2 screen);
std::vector<Vec2> project2_batch(Handle,std::span<const Vec2>,bool inverse=false);
std::optional<Vec3> project3(Handle, Vec3);
// Inverse of project3 at explicit view-space depth (screen coordinates are
// continuous, including offscreen values). No value outside clipping/world limits.
std::optional<Vec3> unproject3(Handle, Vec3 screen);
// One camera/dimensions snapshot; preserve input order and clipped nil slots.
inline constexpr std::size_t max_camera3_points=65536;
std::vector<std::optional<Vec3>> project3_batch(Handle,std::span<const Vec3>,bool inverse=false);
// World-space ray parameterized by view depth, not Euclidean distance.
struct CameraRay3 {Vec3 origin,direction;double near_depth,far_depth;};
std::optional<CameraRay3> camera_ray3(Handle,Vec2 screen);
// Read the nearest rasterized 3D/4D view depth; no value for a clear or
// out-of-bounds pixel. 2D overlays do not modify the depth buffer.
std::optional<double> depth_at(Handle,int x,int y);
// Reconstruct the approximate visible position at the pixel center in one snapshot.
std::optional<Vec3> surface_point3(Handle,int x,int y);
// All depths and the camera come from one framebuffer snapshot.
std::vector<std::optional<Vec3>> surface_point3_batch(Handle,std::span<const std::array<int,2>> pixels);
void line3(Handle, Vec3, Vec3, Color);
void triangle3(Handle, Vec3, Vec3, Vec3, Color);
// Indexed triangles; all vertices/indices are validated before drawing.
void mesh3(Handle, std::span<const Vec3>, std::span<const MeshFace>);
// Immutable native mesh assets; handles are distinct from canvas handles.
Handle create_mesh3(std::vector<Vec3>,std::vector<MeshFace>);
Handle create_box3(Vec3 half_extents,Color);
Handle create_sphere3(double radius,unsigned segments,unsigned stacks,Color);
Handle create_tesseract4(Vec4 half_extents,Color);
Handle create_frustum3(double bottom_radius,double top_radius,double half_height,unsigned segments,Color);
Handle create_simplex4(double radius,Color);
Handle create_cross_polytope4(double radius,Color);
Handle create_torus3(double major_radius,double minor_radius,unsigned segments,unsigned rings,Color);
Handle create_duoprism4(double radius_a,double radius_b,unsigned sides_a,unsigned sides_b,Color);
Handle create_heightfield3(unsigned columns,unsigned rows,double spacing,std::span<const double> heights,Color);
Handle create_textured_mesh3(std::vector<Vec3>,std::vector<Vec2>,std::vector<TexturedMeshFace>);
void close_mesh3(Handle mesh);
void draw_mesh3(Handle destination,Handle mesh,Vec3 scale,Vec3 radians,Vec3 translation);
// Ordered instances of one immutable mesh; all input transforms validated
// before any target mutation. Batch limits cap command and geometry work.
struct MeshInstance3 {Vec3 scale,radians,translation;};
inline constexpr std::size_t max_mesh_instances=4096;
inline constexpr std::size_t max_mesh_instance_work=4194304;
void draw_mesh3_batch(Handle destination,Handle mesh,std::span<const MeshInstance3>);
void draw_textured_mesh3_batch(Handle destination,Handle texture,Handle mesh,std::span<const MeshInstance3>);
void draw_mesh3_batch_lit(Handle destination,Handle mesh,std::span<const MeshInstance3>,Vec3 direction,double ambient);
void draw_mesh3_batch_smooth_lit(Handle destination,Handle mesh,std::span<const MeshInstance3>,Vec3 direction,double ambient);
// Depth-tested triangle-edge wireframe using a caller-selected color.
// Both solid and textured retained geometry can use the same debug draw.
void draw_mesh3_wireframe(Handle destination,Handle mesh,Vec3 scale,Vec3 radians,Vec3 translation,Color);
void draw_mesh3_batch_wireframe(Handle destination,Handle mesh,std::span<const MeshInstance3>,Color);
void draw_textured_mesh3_batch_lit(Handle destination,Handle texture,Handle mesh,std::span<const MeshInstance3>,Vec3 direction,double ambient);

// Flat directional Lambert lighting in world space; normals follow the
// transformed face, including non-uniform or mirrored model scales.
void draw_mesh3_lit(Handle destination,Handle mesh,Vec3 scale,Vec3 radians,
                    Vec3 translation,Vec3 direction,double ambient);
// Opt-in area-weighted normals per shared vertex, Gouraud shading.
void draw_mesh3_smooth_lit(Handle destination,Handle mesh,Vec3 scale,Vec3 radians,
                           Vec3 translation,Vec3 direction,double ambient);

// Read-only geometric mesh picking in continuous screen coordinates. The
// nearest triangle within the camera depth range wins (first face on ties).
// Does not consult texture alpha, other objects, or the depth buffer.
struct MeshPick3 {std::size_t face;double depth;Vec3 position,barycentric;std::optional<Vec2> uv;};
std::optional<MeshPick3> pick_mesh3(Handle destination,Handle mesh,Vec2 screen,
                                     Vec3 scale,Vec3 radians,Vec3 translation);
// Nearest hit across ordered instances of one retained mesh. Stable ties
// favor the earlier instance and earlier face; no canvas mutation.
struct MeshBatchPick3 {std::size_t instance;MeshPick3 hit;};
std::optional<MeshBatchPick3> pick_mesh3_batch(Handle destination,Handle mesh,Vec2 screen,std::span<const MeshInstance3>);


void draw_textured_mesh3(Handle destination,Handle texture,Handle mesh,Vec3 scale,Vec3 radians,Vec3 translation);
void draw_textured_mesh3_lit(Handle destination,Handle texture,Handle mesh,Vec3 scale,
                             Vec3 radians,Vec3 translation,Vec3 direction,double ambient);

struct Mesh3Stats {std::size_t vertices,faces,storage_bytes,uvs;bool textured;};
struct MeshResourceStats {std::size_t count,storage_bytes,scratch_bytes;};
Mesh3Stats mesh3_stats(Handle mesh);
MeshResourceStats mesh_resources();
void textured_mesh3(Handle destination, Handle texture, std::span<const Vec3>,
                    std::span<const Vec2>, std::span<const TexturedMeshFace>);
void textured_triangle3(Handle destination, Handle texture, Vec3 a, Vec3 b, Vec3 c,
                        Vec2 uv_a, Vec2 uv_b, Vec2 uv_c, Color tint);
// Lambert diffuse plus ambient. Direction points toward the light.
Color light3(Vec3 a, Vec3 b, Vec3 c, Vec3 direction, double ambient, Color base);
Vec3 rotate3(Vec3, int axis, double radians);
Vec4 rotate4(Vec4, int axis_a, int axis_b, double radians);
// Batch model-to-world transforms: scale, rotate in the documented order,
// then translate. Input arrays are not modified; invalid output is rejected.
// 3D: X/Y/Z rotations; 4D: XY/XZ/XW/YZ/YW/ZW planes.
std::vector<Vec3> transform3(std::span<const Vec3>, Vec3 scale, Vec3 radians, Vec3 translation);
std::vector<Vec4> transform4(std::span<const Vec4>, Vec4 scale,
                             const std::array<double,6>& radians, Vec4 translation);
std::optional<Vec3> project4(Vec4, double distance);
// Invert the w-perspective projection only when the original w is known.
std::optional<Vec4> unproject4(Vec3 projected,double w,double distance);
// Same clipping as project4, preserving order and absent points.
std::vector<std::optional<Vec3>> project4_batch(std::span<const Vec4>,double distance);
// Compose 4D perspective and the 3D camera; screen tuples retain original w.
std::vector<std::optional<Vec4>> project4_screen_batch(Handle,std::span<const Vec4>,double distance,bool inverse=false);
// True w-plane section of a rotated, translated tesseract. Facet IDs
// 0..7 identify negative/positive X,Y,Z,W cubic facets. No projection.
struct TesseractSlice {
    std::vector<Vec3> vertices;
    std::vector<MeshFace> faces;
    std::vector<unsigned> facets;
};
TesseractSlice tesseract_slice4(Vec4 half_extents,const std::array<double,6>& radians,Vec4 translation,double w);
void line4(Handle, Vec4, Vec4, double distance, Color);
// Clip the original 4D face before projecting to the 3D depth buffer.
void triangle4(Handle, Vec4, Vec4, Vec4, double distance, Color);
void mesh4(Handle, std::span<const Vec4>, std::span<const MeshFace>, double distance);
// Retained 4D assets share the 3D asset pool and handle namespace.
Handle create_mesh4(std::vector<Vec4>,std::vector<MeshFace>);
void draw_mesh4(Handle destination,Handle mesh,Vec4 scale,const std::array<double,6>& radians,Vec4 translation,double distance);
// Read-only geometry hit after 4D near-W clipping and projection.
// Barycentric weights refer to the original 4D triangle, not the fan.
struct MeshPick4 {std::size_t face;double depth;Vec4 position;Vec3 projected,barycentric;};
std::optional<MeshPick4> pick_mesh4(Handle destination,Handle mesh,Vec2 screen,
                                  Vec4 scale,const std::array<double,6>& radians,Vec4 translation,double distance);
struct MeshInstance4 {Vec4 scale;std::array<double,6> radians;Vec4 translation;};
struct MeshBatchPick4 {std::size_t instance;MeshPick4 hit;};
std::optional<MeshBatchPick4> pick_mesh4_batch(Handle destination,Handle mesh,Vec2 screen,
                                               std::span<const MeshInstance4>,double distance);
void draw_mesh4_batch(Handle destination,Handle mesh,std::span<const MeshInstance4>,double distance);
void draw_mesh4_batch_lit(Handle destination,Handle mesh,std::span<const MeshInstance4>,double distance,Vec3 direction,double ambient);
void draw_mesh4_wireframe(Handle destination,Handle mesh,Vec4 scale,const std::array<double,6>& radians,Vec4 translation,double distance,Color);
void draw_mesh4_batch_wireframe(Handle destination,Handle mesh,std::span<const MeshInstance4>,double distance,Color);

// Flat Lambert light in projected 3D, after 4D near-W clipping.
void draw_mesh4_lit(Handle destination,Handle mesh,Vec4 scale,const std::array<double,6>& radians,
                    Vec4 translation,double distance,Vec3 direction,double ambient);

void close_mesh4(Handle mesh);
struct Mesh4Stats {std::size_t vertices,faces,storage_bytes;};
Mesh4Stats mesh4_stats(Handle mesh);

} // namespace raven::graphics
