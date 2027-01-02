#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <optional>
#include "raven/graphics/engine.hpp"

namespace raven::graphics::ui {

using TreeHandle = std::uint32_t;
using NodeId = std::uint32_t;
inline constexpr NodeId no_node=static_cast<NodeId>(-1);
inline constexpr std::size_t max_nodes=8192;
inline constexpr int max_dimension=4096;

enum class Direction : std::uint16_t { Leaf, Row, Column, Grid };
enum class Alignment : std::uint16_t { Stretch, Start, Center, End };
inline constexpr int max_grid_columns=128;
struct Spec {
    Direction direction=Direction::Leaf;
    // 9 bits for columns (max128 + invalid sentinel), 3 per axis.
    // These share the existing word and retain the 24-byte Spec.
    std::uint16_t columns:9=0;
    std::uint16_t align_x:3=0,align_y:3=0;
    int min_width=0,min_height=0;
    int weight=0,padding=0,gap=0;
    static constexpr std::uint16_t alignment_bits(Alignment a){
        const auto value=static_cast<std::uint16_t>(a);return value<=3?value:7;
    }
    constexpr Spec(Direction d=Direction::Leaf,int mw=0,int mh=0,int w=0,int p=0,int g=0,int cols=0,
                   Alignment ax=Alignment::Stretch,Alignment ay=Alignment::Stretch)
        :direction(d),columns(cols>=0&&cols<=max_grid_columns?static_cast<std::uint16_t>(cols):std::uint16_t{511}),
         align_x(alignment_bits(ax)),align_y(alignment_bits(ay)),
         min_width(mw),min_height(mh),weight(w),padding(p),gap(g){}
    bool operator==(const Spec&) const = default;
};
static_assert(sizeof(Spec)==24,"UI specs must retain their compact size.");
struct Rect {
    int x=0,y=0,width=0,height=0;
    bool operator==(const Rect&) const = default;
};
struct Stats {
    std::size_t nodes,capacity_bytes;
    std::uint64_t layout_passes,cache_hits;
    std::size_t widgets,widget_capacity_bytes,paint_capacity_bytes,label_bytes;
    std::uint64_t paint_passes,paint_hits;
    std::uint64_t partial_paints,paint_pixels,last_paint_pixels;
    std::size_t hit_index_capacity_bytes,scroll_capacity_bytes;
    std::size_t placeholder_capacity_bytes,placeholder_bytes;
    std::size_t images,image_capacity_bytes,image_paint_capacity_bytes;
    std::size_t radio_groups,radio_group_capacity_bytes,tab_order_capacity_bytes;
    std::size_t styled_widgets,style_capacity_bytes,rounded_paint_capacity_bytes;
};

// Retained layout tree. Node IDs are stable until the tree is closed; root is 0.
TreeHandle create(Spec root);
NodeId add(TreeHandle, NodeId parent, Spec);
void set(TreeHandle, NodeId, Spec);
// An ordered, prevalidated batch of responsive geometry/own-visibility
// assignments. Nil spec or shown leaves that property unchanged. No layout
// is performed; call layout once after the batch.
struct LayoutUpdate {NodeId node;std::optional<Spec> spec;std::optional<bool> shown;};
std::size_t set_layouts(TreeHandle,std::span<const LayoutUpdate>);
// Row children honor vertical alignment, columns horizontal, grids both.
// Main-axis allocation is still controlled by intrinsic size and weight.
bool set_alignment(TreeHandle,NodeId,Alignment x,Alignment y);
// Move a child before another sibling, or append with no_node. IDs and
// all widget state stay stable; direct virtual-list slots cannot be moved.
bool reorder(TreeHandle,NodeId child,NodeId before);
// Opt-in Tab traversal subset in the supplied order. Empty restores the
// original creation order; pointer and radio-arrow navigation are unchanged.
bool tab_order(TreeHandle,std::span<const NodeId>);
// Hidden subtrees take no layout space. Node IDs and widget state persist.
bool shown(TreeHandle,NodeId);
bool set_shown(TreeHandle,NodeId,bool);
void close(TreeHandle);
// Returns true when recomputed, false on an unchanged cached layout.
bool layout(TreeHandle, int width, int height);
Rect rect(TreeHandle, NodeId);
Rect visible_rect(TreeHandle,NodeId);
// Opt-in vertical scrolling for a column. Its minimum height describes
// the viewport, not the full content. Configure before layout.
void scrollable(TreeHandle,NodeId,bool enabled);
struct ScrollInfo {int offset,maximum;};
ScrollInfo scroll_info(TreeHandle,NodeId);
// Re-layout the current viewport immediately; returns true on a change.
bool set_scroll(TreeHandle,NodeId,int offset);
// Fixed-height logical rows backed by caller-owned direct child slots.
// Up to 1M rows, with a bounded total pixel extent. Scroll moves the
// currently bound slots; the caller consumes events before rebinding them.
inline constexpr int max_virtual_rows=1000000;
inline constexpr int max_virtual_extent=max_ui_geometry/2;
void virtual_rows(TreeHandle,NodeId,int count,int row_height); // count=0,height=0 clears
struct VirtualRange {int first,end;}; // half-open candidate visible range
VirtualRange virtual_range(TreeHandle,NodeId);
bool virtual_start(TreeHandle,NodeId,int first); // bind slot 0 to logical first
enum class VirtualAlign { Nearest, Start, Center, End };
// Scroll to a logical row in the column's padded viewport without
// changing its current slot mappings. Caller consumes old events first.
bool virtual_scroll_to(TreeHandle,NodeId,int index,VirtualAlign align=VirtualAlign::Nearest);
int virtual_index(TreeHandle,NodeId column,NodeId descendant); // -1 outside/inactive

// Reveal a node through its scrollable ancestors in one layout pass.
// Returns true only if offsets changed; an impossible reveal leaves them unchanged.
bool reveal(TreeHandle,NodeId);
// Optional vertical scrollbar. Reserve a gutter only when content overflows.
// Geometry is in viewport coordinates before ancestor clipping.
void scrollbar(TreeHandle,NodeId,bool enabled);
struct ScrollbarInfo {Rect track,thumb;};
ScrollbarInfo scrollbar_info(TreeHandle,NodeId);
NodeId hit(TreeHandle, int x, int y);
Stats stats(TreeHandle);
// Coherent process-wide retained UI storage totals. Vector capacity
// includes inline element records, not allocator overhead or string heaps.
struct Resources {
    std::size_t count=0,nodes=0,widgets=0,vector_capacity_bytes=0,label_bytes=0,placeholder_bytes=0;
    bool operator==(const Resources&)const=default;
};
Resources resources();


enum class WidgetKind { Panel, Label, Button, CheckBox, TextField, Slider, Progress, Image, Radio, Tab, Disclosure, SpinBox, Switch, Paragraph, WrappedParagraph };
// Read-only, application-owned semantic snapshot. Only visible widgets
// appear; text input values are omitted unless explicitly requested.
struct AccessibleWidget {
    NodeId id=no_node,parent=no_node;WidgetKind kind=WidgetKind::Label;Rect bounds{};
    std::string label;std::optional<std::string> text_value;
    bool enabled=true,focusable=false,focused=false;
    std::optional<bool> checked;std::optional<int> range_value;
    int tab_index=-1;
};
std::vector<AccessibleWidget> accessibility_snapshot(TreeHandle,bool include_text_values=false);
struct WidgetSpec {
    WidgetKind kind=WidgetKind::Label;
    std::string label;
    bool enabled=true,checked=false;
    UiTextAlign text_align=UiTextAlign::Left;
    bool operator==(const WidgetSpec&) const = default;
};
struct Theme {
    Color background{14,21,34},panel{24,38,58},button{37,70,101},hover{42,105,143},
          focus{49,128,190},disabled{45,52,64},foreground{230,242,251},accent{82,201,211};
    int scale=2;
    bool operator==(const Theme&) const = default;
};
struct PointerInput {int x=0,y=0,press_x=0,press_y=0;bool pressed=false;};
struct Event {NodeId activated=no_node,focus=no_node,hover=no_node;bool checked=false,redraw=false;};
void widget(TreeHandle,NodeId,WidgetSpec);
// Sparse per-widget RGB overrides. Slot order: normal, hover, focus,
// disabled, foreground, accent. Unset mask bits inherit tree theme.
struct WidgetStyle {
    std::array<Color,6> colors{};
    std::uint8_t mask=0,corner_radius=0,border_width=0;
    Color border{};
    bool operator==(const WidgetStyle&)const=default;
};
bool style(TreeHandle,NodeId,WidgetStyle);
bool corner_radius(TreeHandle,NodeId,std::uint8_t);
bool border(TreeHandle,NodeId,std::uint8_t,Color);
// Optional empty-field hint; not part of the editable value. Empty clears it.
bool placeholder(TreeHandle,NodeId,std::string);
// Borrow a live source canvas (0 unbinds). The caller owns the source.
bool image(TreeHandle,NodeId,Handle,UiImageFit,std::uint8_t opacity);
bool image_region(TreeHandle,NodeId,Handle,UiImageRegion,UiImageFit,std::uint8_t opacity);
bool checked(TreeHandle,NodeId);
bool set_checked(TreeHandle,NodeId,bool);
// Ordered, validated assignment, including radio/tab exclusive peers.
// Count changed target assignments (not the implicit cleared peer).
struct CheckedUpdate {NodeId node;bool value;};
std::size_t set_checks(TreeHandle,std::span<const CheckedUpdate>);
bool enabled(TreeHandle,NodeId);
bool set_enabled(TreeHandle,NodeId,bool);
// Bulk availability changes; validate all targets before applying in order.
struct EnabledUpdate {NodeId node;bool value;};
std::size_t set_enabled_many(TreeHandle,std::span<const EnabledUpdate>);
// Change a display label without replacing the widget or its retained state.
// Text fields use set_value; image widgets have no label.
bool set_label(TreeHandle,NodeId,std::string);
struct LabelUpdate {NodeId node;std::string text;};
// The by-value batch permits moving preallocated strings into widgets only
// after every target and label has been validated.
std::size_t set_labels(TreeHandle,std::vector<LabelUpdate>);
std::string value(TreeHandle,NodeId);
// Replace the value only, retaining widget options and the placeholder.
bool set_value(TreeHandle,NodeId,std::string_view);
// Ordered form updates: validate all values first, then move owned text.
struct ValueUpdate {NodeId node;std::string text;};
std::size_t set_values(TreeHandle,std::vector<ValueUpdate>);
int number(TreeHandle,NodeId);
bool set_number(TreeHandle,NodeId,int value);
// Ordered, validated batch. Returns the number of changed assignments;
// duplicate nodes are allowed and retain sequential semantics.
struct NumberUpdate {NodeId node;int value;};
std::size_t set_numbers(TreeHandle,std::span<const NumberUpdate>);

struct Selection {std::size_t begin,end;};
Selection selection(TreeHandle,NodeId);
// Logical UTF-8 byte offsets on grapheme boundaries; does not change focus.
bool set_selection(TreeHandle,NodeId,std::size_t anchor,std::size_t caret);
font::CaretPosition caret(TreeHandle,NodeId); // content-relative visual x
// Applies an ordered batch to the currently focused enabled text field.
// Text and logical caret follow Unicode 17 default extended grapheme boundaries.
bool edit(TreeHandle,std::span<const TextEdit>);
void theme(TreeHandle,Theme);
void set_font(TreeHandle,font::Handle); // 0 restores the bitmap font
void damage_repaint(TreeHandle,bool enabled); // auto-invalidates on canvas revision changes
void multi_damage_repaint(TreeHandle,bool enabled); // opt-in disjoint partial paint
void pointer_caret(TreeHandle,bool enabled); // opt-in text field click-to-position
void focus_reveal(TreeHandle,bool enabled); // opt-in Tab traversal through offscreen scrollable controls
// Explicit focus without activation; no_node clears. Optional reveal can scroll
// the target into view. Returns true only on focus or viewport change.
NodeId focused(TreeHandle);
bool set_focus(TreeHandle,NodeId,bool reveal_target);
// Tab direction -1/0/+1; keyboard activation is coalesced with pointer press.
Event dispatch(TreeHandle,PointerInput,int tab_direction,bool activate);
struct Activation {NodeId id;bool checked;};
struct ValueChange {NodeId id;int value;};
struct OrderedResult {
    NodeId focus=no_node,hover=no_node;
    bool redraw=false;
    std::vector<Activation> activations;
    std::vector<ValueChange> changes;
};
// Routes a complete ordered prefix to the focus at the moment of each edit.
OrderedResult dispatch_events(TreeHandle,int mouse_x,int mouse_y,std::span<const UiInputEvent>,bool overflow=false);
struct WindowPollResult {
    OrderedResult ui;
    bool quit=false,overflow=false,exposed=false;
    bool resized=false,resize_blocked=false;
    int width=0,height=0;
    int mouse_x=0,mouse_y=0;
};
// Consume one ordered window poll directly, without materializing script events.
// Requires a laid-out tree matching the window, and ordered input enabled.
WindowPollResult poll_window(TreeHandle,Handle window);
// Idle-only bounded wait (0..1000 ms), then the same native dispatch.
WindowPollResult wait_window(TreeHandle,Handle window,int timeout_ms);
// Repaints the viewport in one renderer lock only when dirty, target changes,
// or explicitly forced. Layout must match the destination canvas.
bool render(TreeHandle,Handle canvas,bool force=false);

}
