# Raven UI (early native layout foundation)

Raven UI is an experimental application-toolkit layer built on Raven Graphics.
It is not a complete Qt replacement: native platform widget integration,
OS accessibility, style cascades, full signals and GPU rendering remain
future work. The retained software-rendered controls support text editing
and multiple SDL2 windows, and the dependency-free layout engine remains
usable headlessly from the interpreter and Corvus VM.

A tree persists across frames. Node IDs remain stable until the tree is
closed. Its root is node 0. Nodes use a contiguous vector with intrusive
child/sibling links instead of allocating a child list per widget. Layout
uses two iterative passes (measure and place), no recursion; grid tracks
use bounded stack scratch while ordinary rows and columns require no
temporary track arrays. Calling layout again with the same size and an unchanged
tree is a cache hit, without recomputing rectangles.

## API

A spec is `[direction,min_width,min_height,weight,padding,gap]`.
Direction is `"row"`, `"column"` or `"leaf"`. All numeric fields are
integers 0–4096. Leaves cannot contain children. Row/column layouts stretch
children along the cross axis. Main-axis minimum sizes are measured
bottom-up; positive weights divide extra space, while zero-weight children
keep their measured minimum when space permits. If the available space is
smaller, minimum sizes shrink proportionally; rounding distributes whole
pixels deterministically. Padding and gaps are clamped to available space.
Zero-width or zero-height nodes are not hittable.

A native grid uses a seventh field:
`["grid",min_width,min_height,weight,padding,gap,columns]`.
Columns must be an integer from 1 to 128. Children fill cells in row-major
order, with hidden children compacted and the final unused cells empty.
Each column/row measures the maximum minimum width/height of its children.
When space permits, extra pixels are distributed evenly across tracks;
otherwise minimum sizes shrink proportionally. Child weights do not alter
grid tracks (a grid's own weight still matters in a row or column).
If fewer children are visible than configured columns, only occupied
columns participate. Wrap a grid in a scrollable column for a large
scrolling area; grids themselves do not own scroll state.
Node size remains 64 bytes, and wide grids use the existing compact
visible-child index with a binary row search followed by a binary column
search, rather than allocating separate row objects. See
`examples/graphics/ui_grid_preview.rvn`.

| Function | Result |
| --- | --- |
| `gfx_ui_create(spec)` | Tree handle; root node 0 |
| `gfx_ui_add(tree,parent,spec)` | New node ID |
| `gfx_ui_set(tree,node,spec)` | Change spec, invalidate layout if different |
| `gfx_ui_shown(tree,node)` | Node’s requested visibility, independent of ancestors |
| `gfx_ui_set_shown(tree,node,shown)` | Hide/show subtree, true only on change |
| `gfx_ui_layout(tree,width,height)` | true if recomputed, false if cached |
| `gfx_ui_rect(tree,node)` | [x,y,width,height] after layout |
| `gfx_ui_hit(tree,x,y)` | Deepest node at the point, -1 outside |
| `gfx_ui_stats(tree)` | nodes, capacity_bytes, layout_passes, cache_hits |
| `gfx_ui_resources()` | Global count, nodes, widgets, vector_capacity_bytes, label_bytes, placeholder_bytes |
| `gfx_ui_close(tree)` | Release tree and all nodes |

Hidden nodes and their descendants retain stable IDs and widget values but
consume no minimum size, weight, or gap in the parent layout. Hidden geometry
has zero width and height and cannot receive pointer or keyboard focus.
The node's own requested visibility is returned by `gfx_ui_shown`; hiding an
ancestor does not change descendant flags. Re-layout after a visibility
change. Scroll offsets inside a hidden subtree reset to zero; parent scroll
offsets clamp to the newly visible content. A repeated assignment is a
no-op. Ordinary layouts without hidden nodes keep their separate fast path.

Rect and hit queries reject dirty layout. viewport width/height can be
0–4096; up to 8,192 nodes per tree, 64 trees and 32,768 live nodes across
trees. Explicitly close trees when the application no longer needs them.
Node storage grows explicitly by doubling from one node to at most the
8192-node per-tree limit, avoiding standard-library implicit growth beyond
that limit. `capacity_bytes` measures the reserved contiguous node storage, not
total process memory, allocator metadata, canvas storage or other objects.

`gfx_ui_resources()` checks retained UI storage across all live trees in one
coherent registry snapshot. Compare before creating an app and after closing
its trees: the totals should return to the earlier values. `vector_capacity_bytes`
sums the reserved node/widget, paint, hit-index, scroll, placeholder, image,
radio, tab-order and style record arrays; label and placeholder lengths are
reported separately (not allocation capacities and not additive RSS). The
snapshot scans at most 64 trees and 32,768 nodes; use it for diagnostics,
not in the frame loop. It excludes allocator overhead, string heap capacity,
canvas pixels, font objects and OS resources. Image and font handles are
borrowed and remain the application owner's responsibility.

The public API serializes access with a registry mutex; this is not a
multithreaded native widget system. Hit testing preserves the deepest
containing node, including gaps and zero-size nodes. Wide sibling groups
(16 or more children) use a compact layout-time index and binary search;
narrow trees retain the reverse linear scan. Repeated coordinates reuse
the last result until the next actual layout pass. The additional
`hit_index_capacity_bytes` counter measures reserved sibling-index storage
(4 bytes per indexed child plus group records, excluding vector overhead).
Small trees without wide sibling groups allocate no index storage.
The optional `ui_hit_bench` target reports exact-output-checked random and
repeated-coordinate hits, relayout time, and reserved index storage on
flat, grid and small synthetic trees. These are API timings, not FPS.

Use `raven --vm examples/graphics/ui_dashboard.rvn` from the repository or
extracted package root to render an example into `raven-ui-dashboard.ppm`.
The same native layout APIs work with visible SDL2 windows. For a click on
a leaf node, combine `gfx_ui_hit` with `input.left_press_x/y`, checking
the primary-button edge; use current pointer position for hover.

Run `raven --vm examples/graphics/ui_window.rvn` for a small interactive
application using the same stable IDs and click routing. For a bounded
dummy-driver test set `RAVEN_UI_SMOKE=1` (three frames).

Build the optional Release benchmark with
`cmake --build build --target ui_layout_bench`. It checks 4,096 retained
nodes, reports reserved node bytes and median times for 1,000 changed
layouts and 100,000 cache hits, separately. These are layout-only CPU
measurements, not full window rendering or a comparison against Qt.

## Retained controls and repaint cache

Attach reusable widgets to layout nodes with
`gfx_ui_widget(tree,node,[kind,label,enabled,checked])`. Supported kinds
are `panel`, `label`, `paragraph`, `wrapped_paragraph`, `button`,
`checkbox`, `switch`, `radio`, `tab`, `disclosure`, `text`,
`slider`, `spinbox`, `progress` and `image`. Only panels can occupy
container nodes; other widgets use leaves. Labels are UTF-8 strings up to
256 bytes (the current bitmap font renders unsupported characters as a
fallback). Checked state applies to checkboxes and radio buttons; use
`gfx_ui_checked(tree,node)` to read it. Widget state and paint commands are
stored separately, so pure layout records remain compact.

For application-driven changes, `gfx_ui_set_checked(tree,node,checked)` sets
a checkbox without an activation event. Query or update the enabled state
with `gfx_ui_enabled(tree,node)` and `gfx_ui_set_enabled(tree,node,enabled)`.
Disabling a focused or hovered control clears its focus/hover and cancels
its pointer capture. Enabled state applies to that widget, not its descendants.
Setters return true only when the state changes, and do not relayout the tree.

An optional fifth widget field sets horizontal text alignment:
`["label","Title",true,false,"center"]` (or `"left"` / `"right"`).
Existing four-field calls remain left-aligned. Alignment is relative to
the widget's padded text area (after a checkbox indicator, if present),
using bitmap cell size or scalable font metrics. Labels that are wider
than their area keep the original left edge and clip rather than move
off-screen. Multiline bitmap labels align as a block. Text fields retain
left alignment and their existing editable caret/selection geometry.
Alignment changes invalidate only the affected widget, not the layout.

`gfx_ui_dispatch(tree,input,tab_direction,activate)` uses the map returned
by `gfx_poll`, a tab direction (-1 backward, 0 none, +1 forward) and a
boolean activation key edge. It returns
`{activated,focus,hover,checked,redraw}`; node IDs are -1 when absent.
Tab traverses enabled, nonempty interactive controls in node-ID order.
Pointer activation is on primary press at the recorded press position,
not release or hover; pressing outside clears focus. Keyboard activation
targets the focused control; a pointer press takes priority if both occur.
Checkboxes toggle automatically. The dispatch output is an event summary
and may coalesce fast simultaneous inputs; it is not an ordered signal queue.

Customize colors and bitmap text scale with
`gfx_ui_theme(tree,[background,panel,button,hover,focus,disabled,foreground,accent,scale])`.
Each color is [r,g,b] (0–255), and scale is 1–4. The default theme is dark.

`gfx_ui_render(tree,canvas,force)` validates that the viewport matches the
canvas. By default it paints the full viewport in one renderer lock and clips text
to each widget's rectangle. A clean tree on the same canvas returns false
without modifying pixels; layout, widget, interaction or theme changes
invalidate painting. A different canvas also triggers repaint. Pass true
to force repaint when external code has changed the framebuffer. With `gfx_ui_damage(tree,true)`, the same retained tree can instead repaint
only affected regions when safe, as described in the damage section below.

`gfx_ui_stats` also exposes widgets, widget_capacity_bytes,
paint_capacity_bytes, label_bytes, paint_passes and paint_hits. Storage
counters cover the reserved widget and paint-record arrays; label_bytes
is the sum of text lengths (not string allocation overhead). These are
not total RSS or framebuffer memory measurements.

Run `raven --vm examples/graphics/ui_controls_preview.rvn` for a headless
preview, or `raven --vm examples/graphics/ui_controls.rvn` for a native control
demo. Tab/Shift+Tab changes focus, Space/Enter activates, or click a button.
Set `RAVEN_UI_SMOKE=1` for a three-frame dummy-driver smoke. Build
`ui_widgets_bench` for 256 controls in a 1024×768 software framebuffer;
its two measurements are full repaint and cached no-paint calls, not FPS
of a visible desktop application. Optional scalable and shaped fonts,
semantic accessibility snapshots and independently routed SDL2 windows
are described below and in the graphics guide. OS accessibility adapters,
native widget integration and comprehensive platform signals remain future work.

Offset-only scrolling through direct scroll setters, wheel routing and
scrollbar gestures invalidates the affected old viewport region (including
its scrollbar) rather than the entire tree when damage repaint is enabled.
If hover/focus changes outside that area, their old/new regions are included.
Large combined regions fall back to a full repaint.
For a single already-laid-out scroll viewport, offset-only updates reuse
measured sizes, child ordering and the wide hit index. The changed subtree
rectangles and clipped visibility are translated without extra allocation;
multiple changed nested viewports and structural changes retain the full
layout path. Pointer capture and visible focus rules are unchanged.
The `ui_thumbnail_browser_bench` target reports offset-only layout separately
from scripted scroll plus software repaint; neither is visible-window FPS.

## Image views

Use a leaf image widget with an empty label:
`gfx_ui_widget(tree,node,["image","",true,false])`, then bind a source canvas
with `gfx_ui_image(tree,node,source,"contain",255)`. Fit modes are
`contain` (preserve aspect ratio and center on the panel background) and
`stretch` (fill the widget). Append `_smooth` for opt-in bilinear
sampling: `contain_smooth` and `stretch_smooth`. Opacity is 0–255. Setting source to 0 unbinds
the image. The source may be a loaded PPM, a headless drawing surface, or a
different window surface; its owner must keep it live while bound.

To display just one region of an image atlas, use
`gfx_ui_image_region(tree,node,source,[x,y,width,height],"contain",255)`.
The source rectangle uses pixel coordinates, must be nonempty and fit the
source canvas. Multiple widgets can borrow different regions from one canvas
without creating or copying individual thumbnail surfaces. Fit, opacity,
clipping and revision tracking are the same as for full images. If a source
is resized so a visible region no longer fits, rendering rejects it before
painting the destination; update or unbind that region.

Image views use nearest-neighbor sampling by default, preserving pixel
art and its existing fast path. The smooth modes sample fixed-point
pixel centers, interpolate premultiplied RGB/alpha (transparent colored
pixels cannot create halos), clamp to the selected atlas rectangle, and
compose over the opaque UI surface. Both sample the source under the
renderer lock without an intermediate image copy or added retained state. A visible source revision
change invalidates the image's region on the next poll, wait or render;
hidden images do not redraw. A closed visible source or rendering it into
itself raises an error before the destination is painted. Change values or
unbind without relayout. Image binding/storage statistics are separate from
ordinary nodes/widgets. Revision polling batches visible images under one
graphics lock and reuses sparse image paint storage. The optional
ui_image_cache_bench CMake target verifies 1,024 live images and measures
10,000 unchanged-frame render calls. The optional ui_thumbnail_browser_bench
target models 1,000 thumbnails using one atlas and a separate live preview.
It verifies complete frames against a forced-full reference, then measures
p95 headless idle calls, scroll and preview-only updates, along with repaint
pixels and canvas storage. It is not a real-window FPS or RSS measurement.

## Single-line text fields

Create a leaf widget with `gfx_ui_widget(tree,node,["text","Initial",true,false])`.

Use `gfx_ui_placeholder(tree,node,"Search projects")` to show a muted hint
when the actual value is empty (including while focused). The hint is not
part of the value, selection, clipboard text or caret geometry; typing
replaces its visible appearance and removing the actual value shows it
again. Passing an empty string removes the hint. The function returns true
only when the hint changes and accepts valid single-line UTF-8 up to 256
bytes. A hint is removed when the widget changes from a text field to a
different kind. A hidden hint update does not redraw or relayout the UI.
`gfx_ui_stats` separately reports sparse placeholder capacity and text bytes.
The value is limited to 256 bytes of valid single-line UTF-8; malformed
sequences, control characters and line breaks are rejected. The insertion
caret moves on Unicode 17 extended grapheme-cluster boundaries (logical order).
Read the field with `gfx_ui_value(tree,node)`. Changing its initial value
through widget configuration resets the caret to the end. Use
`gfx_ui_set_value(tree,node,text)` to replace just the value while retaining
the enabled state, hint and other widget settings. A changed value resets
selection and moves the caret to the logical end; assigning the same value
preserves selection and avoids a redraw. The setter rejects invalid text
without modifying the field. For form loading, `gfx_ui_set_values(tree,
[[node,text],...])` updates up to 8192 text fields/ordered assignments
in one operation. Every target and UTF-8 value is validated before any
assignment. Returns the number of changed assignments; duplicate fields
have sequential semantics. Changed values reset caret and selection,
identical values preserve them; hints, enabled state, focus and other
widgets remain unchanged. This issues retained damage, not a layout or
user edit event.

Try `raven examples/graphics/form_studio.rvn` for an original retained
workspace form with five input fields, ordered preset loading and reset
buttons. Headless mode exercises load/no-op/reset/reload and writes a PPM.
Set `RAVEN_FORM_STUDIO_WINDOW=1` for interactive SDL input, Tab navigation
and event-driven repaint; Esc exits. This demo uses in-memory presets,
not filesystem persistence.

For a window, call `gfx_text_input(window,enabled)` on the main thread
when text focus changes. It starts/stops SDL2 text input; headless canvases
do not provide OS input. `gfx_poll(window)` now also returns
`text_events` (ordered pairs `[action,text]`) and `text_overflow` (true
if more than 128 edit events arrived in that poll). Actions:

| ID | Action |
| --- | --- |
| 0 | Insert valid UTF-8 text |
| 1 | Backspace |
| 2 | Delete |
| 3 | Move left |
| 4 | Move right |
| 5 | Home |
| 6 | End |
| 7 | Visual left (explicit edit API) |
| 8 | Visual right (explicit edit API) |
| 9 | Extend selection logically left |
| 10 | Extend selection logically right |
| 11 | Extend selection visually left |
| 12 | Extend selection visually right |
| 13 | Extend selection to logical Home |
| 14 | Extend selection to logical End |
| 15 | Select all |

Non-insert events require an empty string. SDL committed text and repeated
editing keys retain their order within one poll. Excess events are dropped
and flagged; invalid SDL text is ignored. Call `gfx_ui_dispatch` first to
set focus, then `gfx_ui_edit(tree,input.text_events)` to apply edits only
to the enabled focused text field. The edit API rejects invalid batches
before applying any event and returns whether value, caret or selection changed.
Insertions beyond 256 bytes are ignored as a whole. It also accepts synthetic
batches in headless applications. The caret scrolls horizontally into the
visible viewport and invalidates cached paint when it changes.

The legacy two-stage dispatch/edit API coalesces mouse/Tab focus and text
edits per poll; input uses the focus selected by dispatch. For correct
ordered routing across multiple focus transitions, use the API below. Text fields
do not emit button activation on click/Enter. Clipboard is described below; IME preedit remains future work. The built-in bitmap font alone
does not shape complex scripts; optional shaped fonts are described below. Non-ASCII codepoints are preserved in values,
but the current ASCII bitmap renderer draws fallback glyphs instead.
See `examples/graphics/ui_text.rvn` and `ui_text_preview.rvn`.

## Ordered desktop UI input

Enable ordered event collection with `gfx_ui_input(window,true)` and
committed SDL text input with `gfx_text_input(window,true)`. Keep text
input enabled for the desktop form to capture characters before and after
focus changes in the same poll; the dispatcher ignores text when a
non-text control has focus. This is independent of the legacy
`text_events` API, so games that do not opt in retain the snapshot path.

`gfx_poll` exposes `ui_events` as ordered `[action,x,y,text]` entries
and `ui_overflow` when the 256-event prefix is full. Actions 0–6 are
the text-edit IDs above; 7 is a primary mouse press at x/y, 8 is
forward Tab, 9 backward Tab, 10 keyboard activation (Return, Space,
keypad Enter), 11 visual left, 12 visual right. Actions 13–19 map to explicit edit IDs 9–15 respectively. Shift+Left/Right produces 15/16, Shift+Home/End 17/18, Ctrl+A or GUI+A 19. Optional pointer drag actions 20/21/22 are described below. The legacy text_events snapshot retains its old logical edit IDs. Non-insert events use an empty string. Repeated edit keys
are retained, repeated Tab/activation keys are ignored. Mouse/Tab/text
entries retain SDL queue order, including equal timestamps. Hover uses
the final mouse position and is tested once per dispatch; a pointer
press uses its own coordinates. The ordered route uses actual queued
events, not inferred snapshot transitions.

`gfx_ui_dispatch_events(tree,input)` validates the entire bounded batch
before mutation, then routes each event to the focus at that event's
position in the queue. It returns `{focus,hover,redraw,activations}`,
with ordered `[node,checked]` entries for button and checkbox
activations. A text field does not emit activation; it receives text or
edit actions while focused. Do not also call the legacy dispatch/edit
path for the same poll. An overflow drops the suffix; the application
can report lost input. The dispatcher accepts synthetic input maps for
deterministic headless tests. Extended IME preedit messages are released,
but preedit composition/rendering is not implemented.

See `examples/graphics/ui_ordered.rvn` and `ui_ordered_preview.rvn`.

## Scalable text in retained widgets

`gfx_ui_font(tree,font)` selects an optional font face loaded at a specific
pixel size using `gfx_font_load`. Pass handle 0 to restore the fast,
dependency-free bitmap font. Single-line UTF-8 widget labels and text fields
use clipped antialiased rasterization and a pixel-positioned caret. The fixed
bitmap renderer remains the fallback for malformed or multiline labels.
Keep the font alive until the tree stops using it; closing a font invalidates
further paint calls on trees that reference it. Check `gfx_font_available()`
before requesting a font in portable apps. Basic fonts still use logical left-to-right layout; an optional shaped
font can resolve RTL and complex scripts as described below. See
`examples/graphics/font_preview.rvn`; set `RAVEN_TEST_FONT` to an installed
outline font to exercise scalable glyphs.

With the Release `ui_widgets_bench` target, pass an optional font path to
measure the same 256 controls with a 16-pixel scalable font and report its
cache hits, misses and mask storage alongside software repaint timings.
This still does not measure visible presentation or Qt.

## Bidirectional fields and labels

Select a shaped font with `gfx_font_load_shaped` and `gfx_ui_font` after
checking `gfx_font_shaping_available()`. The same layout is used for
labels, buttons and text fields. The caret is positioned from the complete
shaped line and scrolled into view, including pure RTL and mixed-direction
fields. Text storage remains logical UTF-8 and ordinary Left/Right, Backspace
and Delete operate on default extended grapheme clusters (Unicode 17,
UAX #29). That preserves combining marks, emoji ZWJ sequences, flags and
Indic conjuncts. The ordered SDL path emits visual arrow actions; logical Left/Right remain
available for apps and older input streams. See the visual navigation
contract below. Selection is described below; IME preedit remains separate work. Fonts with missing script coverage
still use their missing glyph.

### Grapheme-safe editing

The default Unicode 17 grapheme rules use a generated compact property table
(`scripts/generate_grapheme_tables.py`, Unicode License V3), independent of
font dependencies. ASCII text fields keep a constant-time byte-edit fast
path; non-ASCII boundary scans are linear, allocation-free and limited by
the 256-byte field cap. Inserting or deleting text can join neighboring
clusters; in that case the caret snaps forward to the next valid cluster
boundary. The 766 official Unicode grapheme conformance cases are included
in the regression suite. See `examples/graphics/ui_grapheme_preview.rvn`.

The optional `ui_text_edits_bench` target measures paired logical
Left/Right operations at the end of equal 240-byte ASCII and Hebrew-marked
fields, separately. It reports median time for 100,000 pairs, excluding
painting, SDL input and display presentation.

### Visual arrow navigation and caret affinity

The ordered SDL2 input stream emits actions 11/12 for physical Left/Right.
The old summary `text_events` and explicit actions 3/4 remain logical
grapheme navigation. `gfx_ui_edit` also accepts actions 7/8 for visual
Left/Right. Home/End and Backspace/Delete still operate on logical
graphemes. Basic/bitmap fonts treat visual arrows like logical arrows.

Shaped fonts precompute bounded visual caret stops at extended grapheme
boundaries. A mixed-direction logical boundary can have two visual
positions (leading and trailing affinity). Arrow movement walks the stops
in ascending/descending screen x; equal-x positions have deterministic
logical-byte ordering, so an affinity change can occur without pixel
movement. Movement is reversible across successive stops. In a ligature,
the engine uses valid font-authored GDEF caret positions when available,
otherwise interpolates inside the cluster; it does not split combining
graphemes into independent stops. The original 1.3 KiB regression
font generated by `scripts/generate_visual_caret_fixture.py` verifies
that a non-midpoint GDEF ligature caret is respected.

`gfx_ui_caret(tree,node)` reports `[logical_utf8_byte,content_x,trailing_affinity]`.
The coordinate excludes widget padding and horizontal scroll. Platform-specific visual Home/End and IME preedit remain future work. See `examples/graphics/ui_visual_caret_preview.rvn`.

Passing an optional font path to the Release `ui_text_edits_bench` target
also measures repeated physical Left/Right at the visual right edge of
the same Hebrew-marked field, using a shaped font and its hot layout cache.

### Pointer placement

Call `gfx_ui_pointer_caret(tree,true)` to opt into click-to-position for
text fields (both legacy dispatch and ordered input). Old applications
that rely on a press only changing focus can leave it disabled. A click
uses the recorded primary press coordinates, subtracts widget padding and
accounts for the focused field's horizontal caret scroll; later text
events in the same poll insert at the clicked grapheme boundary. A field
that was not focused is hit-tested in its unscrolled position.

Shaped fonts locate the nearest cached visual stop by binary search,
including bidirectional affinity. Basic fonts use a single metrics pass;
bitmap fields choose the nearest displayed grapheme boundary. Exact
midpoint ties prefer the left stop; when several positions coincide at
the focused field's current x, the existing affinity is retained.
`gfx_font_hit_caret(font,text,x)` exposes the font-only hit test, returning
`[logical_utf8_byte,content_x,trailing_affinity]` with x measured from
the line origin. Ordered pointer dragging and clipboard are described below. See `examples/graphics/ui_pointer_caret_preview.rvn` and
`bidi_window.rvn`.

With a shaped font argument, `ui_text_edits_bench` additionally measures
100,000 nearest-stop hit queries on the same cached Hebrew field. This
counts font-only hit testing, not SDL, UI dispatch or painting.

### Text selection

Shift+arrows extend a logical UTF-8 grapheme range using the physical
visual caret stops; Shift+Home/End extend to logical line boundaries.
Ctrl+A (or Command+A) selects all in ordered desktop input. Headless
programs can send explicit selection edit IDs 9–15. Query the range
with `gfx_ui_selection(tree,node)`: `[begin_byte,end_byte]`, sorted,
half-open and always grapheme-aligned; a collapsed range means no
selected characters. Selection is retained per field but painted only
while it is focused. A click with pointer placement enabled collapses
the range. Logical arrows collapse to the corresponding logical
endpoint; visual arrows choose the endpoint on the requested screen
side. A plain Home/End moves to the respective logical boundary.

Use `gfx_ui_set_selection(tree,node,anchor_byte,caret_byte)` to set a
text-field selection or insertion caret programmatically. Both offsets
must be logical UTF-8 byte positions on Unicode 17 grapheme boundaries;
an equal pair collapses the selection and a reversed pair preserves the
active caret direction. Invalid offsets do not modify the field. The
operation works without focus or activation, resets mixed-direction
visual affinity to the default logical position and returns whether the
retained caret/selection changed. It does not emit a user edit event,
rewrite text, or relayout the tree.

Insert replaces the selected range atomically, subject to the 256-byte
limit after replacement. Backspace/Delete remove the entire selection.
Mixed-direction selection may be drawn as multiple disjoint highlighted
rectangles, including partial ligatures at their font-authored caret
positions. The spans are computed from the already-cached shaped layout
only when a selected field needs paint, without additional retained
per-field buffers. The bitmap fallback clips highlights to the visible
cells. Selection changes invalidate paint, not layout. Clipboard is described below; composition IME preedit is not yet implemented.
See `examples/graphics/ui_selection_preview.rvn`. The optional shaped-font
benchmark reports 10,000 cached selection-span computations separately
from painting and also reports retained widget/paint capacity bytes.

### Ordered pointer drag selection

Enable `gfx_ui_input(window,true)`, `gfx_ui_drag_input(window,true)`
and `gfx_ui_pointer_caret(tree,true)` for desktop text-field drag
selection. The opt-in drag stream appends these IDs without changing
the old edit/focus actions:

| Ordered action | Meaning |
| --- | --- |
| 20 | Primary pointer move while pressed, at x/y |
| 21 | Primary pointer release, at x/y |
| 22 | Cancel capture (focus loss, lost primary state or disabling capture) |

The legacy snapshot path and ordered input without drag opt-in retain
their old event streams. Consecutive motion samples are coalesced into
the final coordinates (including across SDL retrieval batches) but
never across another routed event. Press captures the focused text
field; dragging over other controls does not activate or focus them.
Hit tests use the scroll of the displayed frame; moving past either
horizontal field edge selects to that visual line endpoint. Release
at the same x as the previous move does not advance the caret again
after scrolling. Release, keyboard edits, focus changes, geometry
changes and an overflowed prefix terminate capture while preserving
the selected range. A lost release cannot leave an active drag after
an overflow; pass the complete `gfx_poll` map including `ui_overflow`
to the dispatcher. Native callers can pass the optional overflow
boolean to `ui::dispatch_events`. Synthetic input maps may omit it.

Headless code can send the same ordered actions; no SDL dependency is
required for selection or rendering. See
`examples/graphics/ui_drag_preview.rvn` and the interactive
`ui_ordered.rvn` / `bidi_window.rvn` examples. Continuous
time-based auto-scrolling outside the field and native IME
composition are future work. The Release `ui_text_edits_bench` target
reports 100,000 pointer move dispatches with one captured text field
(ASCII and optionally cached shaped Hebrew), excluding SDL polling,
Raven map conversion and painting.

### Direct native UI poll and clipboard shortcuts

Use `gfx_ui_poll(tree,window)` instead of calling both `gfx_poll`
and `gfx_ui_dispatch_events` for a retained desktop UI. The tree must
already be laid out at the window dimensions and ordered input must
be enabled. Invalid windows, dimensions or layout are rejected before
the input queue is drained. The return map contains the same focus,
hover, redraw and activations fields as the ordered dispatcher, plus
`quit`, `ui_overflow`, `mouse_x` and `mouse_y`. A quit event skips
UI dispatch and cancels pointer capture. Key queries still work.

The native route avoids building the legacy text event list, the raw
Raven event arrays/maps, and the conversion back into native UI events.
It continues using the same bounded ordered prefix and dispatch rules.
Do not poll the same window twice per frame. The raw APIs are unchanged
for games, custom routing and synthetic headless input. See the
interactive `ui_ordered.rvn` and `bidi_window.rvn` examples.

Call `gfx_ui_clipboard_input(window,true)` explicitly to opt in to
Ctrl/Cmd+C, X and V on the direct native route only; it returns whether
the optional SDL2 clipboard symbols are available. Window and text
input must be enabled, and the action applies only to the focused
enabled text field. Copy/cut require a nonempty selection; cut deletes
only after the clipboard write succeeds. Paste rejects empty, multiline,
malformed UTF-8, or >256-byte content and respects the field limit after
replacement. Repeated shortcut keydown events are ignored. The raw
`gfx_poll` route never reads or writes clipboard data, and synthetic
Raven event maps cannot invoke clipboard commands. Clipboard data is
never placed in event maps. Window bindings respect the FFI sandbox
permission. SDL may allocate its own full clipboard payload before
Raven checks the length; Raven retains at most 256 bytes and always
releases the SDL allocation. Tests use the SDL dummy driver's synthetic
clipboard only. Optional backend absence leaves other UI input usable.

The optional Release target `ui_native_poll_bench` uses SDL dummy-driver
synthetic events and calls the actual Raven builtins (128 events × 1000
polls per sample). It compares raw-map dispatch with direct poll,
excluding event enqueue time, painting and presentation.

### Idle event waiting

Static desktop forms can use `gfx_ui_wait(tree,window,timeout_ms)`
in place of `gfx_ui_poll` and a short timer sleep. The bounded timeout
is 0–1000 milliseconds. A dirty or first frame skips waiting so that
the interface paints immediately; otherwise SDL2 waits for an event or
timeout on its video/main thread. The wait leaves the first event in
the queue and releases both Raven registries while sleeping, allowing
worker threads to use headless canvases and layout trees. The ordered
poll consumes the queue once, including irrelevant events, so the same
stale event does not repeatedly wake the form. With multiple windows,
the poll routes events for other windows into their bounded private
queues. Waiting on one window may wake because another window received
input; poll all live windows each iteration. An already queued event
for any live window skips waiting.

The summary map from both native routes includes `exposed`. When a
window is exposed, shown, maximized or restored, present the last
cached frame even if `gfx_ui_render` returns false. For example:

```raven
let e=gfx_ui_wait(tree,window,250);
if(!e.quit){
    if(gfx_ui_render(tree,window,false)||e.exposed){gfx_present(window);}
}
```

A window-manager close event sets `quit`. Animation/game loops should
continue using nonblocking polling. Timers can choose a shorter wait
based on their deadline; no fixed polling interval is required.
The optional SDL wait symbol must be available for idle waiting. The
SDL dummy-driver idle benchmark compares the old 1ms polling loop
with bounded waiting; it does not measure physical display latency.

### Opt-in damage repaint

For a retained form that owns its canvas, call
`gfx_ui_damage(tree,true)`. The default remains the old full repaint.
The tree collects a bounded union of affected widget rectangles
(including previous and current hover/focus, text and selection edits,
and checkbox/configuration changes). When damage covers at most half
the viewport, only that rectangle is cleared (color and allocated depth)
and intersecting widgets are painted in their original order. Each
fill, border, checkbox, text glyph, selection and caret is clipped to
that rectangle, including overlapping parent panels. Layout changes,
theme/font changes, new canvas, high coverage and forced renders use
a full repaint. No additional per-widget records or per-pixel buffers.

A canvas revision automatically invalidates the damage cache after
other 2D/3D/4D draws, blits, camera/depth resets, or another tree's paint.
On the next render the opt-in tree restores its full appearance; a
stale partial paint is rejected before it changes pixels and retried
as a full repaint. The legacy cache behavior remains unchanged when
damage repaint is disabled. A new canvas or layout also repaints fully.
Stats expose
`partial_paints`, cumulative `paint_pixels` and
`last_paint_pixels` (cleared area, not glyph/overdraw counts).
The `ui_widgets_bench` Release target compares 100 updates to one
of 256 controls with full vs damage repaint, excluding presentation.
See `examples/graphics/ui_damage_preview.rvn`.

### Partial texture presentation

Native SDL presentation tracks pending canvas mutations until a
successful `gfx_present(window)`. A partial retained UI paint adds
its rectangle to the pending union; multiple partial paints before
presenting are accumulated. The first frame, full paint, other drawing
API calls, texture reset and a pending union covering over half the
viewport require full upload. An unchanged canvas skips texture upload
while still clearing/copying/presenting the retained texture (for
example on an expose event). A renderer-device reset recreates the
texture before the next present. Failed uploads do not discard pending
damage. This reduces transfer volume without changing the canvas or
the renderer's full presentation semantics.

`gfx_present_stats(window)` returns `frames`, `full_uploads`,
`partial_uploads`, `skipped_uploads`, `uploaded_pixels` and
`last_upload_pixels` (RGBA pixels, four bytes each). On a headless
canvas these counts remain zero. The optional SDL dummy Release
`ui_present_bench` compares updating one of 256 widgets, including
the full SDL clear/copy/present path but not a physical GPU/display.

### Exclusive radio buttons

Use `gfx_ui_widget(tree,node,["radio",label,enabled,checked])`.
Direct sibling radio widgets form one exclusive group: selecting one clears
the previous selection in that parent, independent of other groups.
Selecting an already checked radio does not toggle it off. Programmatic
`gfx_ui_set_checked(tree,node,true)` selects it; false permits no selection.
Reconfiguring a selected radio as another widget kind releases the group
selection. Hidden or disabled radios retain selection until another
member is selected, but cannot be activated by input.

Click or Tab/Shift+Tab followed by Space/Enter to activate. In ordered
input, Left/Up and Right/Down move to the preceding/next eligible sibling
and wrap; Home/End choose endpoints. When focus reveal is enabled,
an off-screen eligible sibling can be scrolled into view. The selected
radio is reported in `activations` with checked=true; changes to the
previous radio do not synthesize a separate activation. Ordinary text
field editing and slider actions remain distinct. The round indicator
and changed-state repaint are native software paint operations. Only
groups with a selected radio retain a compact selection record; inspect
`radio_groups` and `radio_group_capacity_bytes` in `gfx_ui_stats`.

See `examples/graphics/ui_radio_preview.rvn` for two linked-independent
settings groups.

### Slider and progress controls

The existing four-element widget spec supports the new names
`"slider"` and `"progress"`, with a label, enabled flag and
`checked=false`. Use `gfx_ui_number(tree,node)` to get the integer
value (0–1000), and `gfx_ui_set_number(tree,node,value)` to set it
(returning whether it changed). Fractional/out-of-range values and
non-range widgets are rejected. Configuration changes within the
same kind preserve the numeric value; switching kind starts at zero.
Progress is noninteractive and skipped by Tab. Both can be updated
programmatically, including when disabled.

An enabled horizontal slider can be clicked or dragged with ordered
input and drag enabled. The left/right track endpoints map to 0/1000;
capture stays with the slider until release, cancellation, focus change
or an edit. Ordered input supports Left/Right and Down/Up (step 10),
Shift+arrows and PageDown/PageUp (step 100), Home/End (endpoints),
even when native text input is off. Range-only action IDs 27–32 are
decrease, increase, page decrease, page increase, minimum and maximum;
their synthetic event shape is [action,x,y,""]. These actions never edit
text fields or activate buttons. With native text input enabled, the
existing Left/Right, Shift+Left/Right and Home/End edit actions continue
to work on both text fields and sliders. Values clamp at the endpoints,
and other edit/clipboard/activation commands are ignored. The optional
ordered result field `changes` contains `[node,value]` for each
actual slider value change in input order (no duplicate unchanged
values or synthetic button activations). Programmatic updates do not
enqueue notifications. Legacy dispatch supports click-to-set;
query the new value if needed. Use the ordered route for drag and
per-event change notifications.

Both controls use the retained record's existing small position field
and preserve the old widget-spec shape and action IDs. Tracks, labels
and slider thumbs are clipped to their widget and the damage region.
See `examples/graphics/ui_range_preview.rvn` and
`ui_range_window.rvn`.

## Scrollable columns and wheel input

Opt in before layout with `gfx_ui_scrollable(tree,column,true)`. A scrollable
column's minimum height describes its viewport, not all its children. Its
children keep their minimum heights and requested gaps when they overflow.
Nested scroll columns are supported; each clips descendants to its padded
content area, including paint, damage repaint and pointer hit tests.

- `gfx_ui_scroll_info(tree,column)` returns `[offset,max_offset]` after layout.
- `gfx_ui_set_scroll(tree,column,offset)` clamps the pixel offset, immediately
  recomputes the current layout if changed, clears pointer capture, and returns
  true on a change. Applications can also drive it with a button or slider.
- `gfx_ui_visible_rect(tree,node)` returns the clipped canvas rectangle,
  `[0,0,0,0]` for a fully clipped node. `gfx_ui_rect` continues to return raw
  layout coordinates, which may now be outside the canvas.
- Off-screen controls cannot receive pointer or keyboard focus. Scrolling
  invalidates the full viewport; other widget edits retain damage repaint.
- Turn off scrolling before changing a column to another direction.

Only trees with a scrollable column allocate clip and scissor arrays.
`scroll_capacity_bytes` reports their reserved storage plus scroll state
records, excluding vector objects. Ordinary node and paint record sizes
are unchanged.

Enable ordered input with `gfx_ui_input(window,true)` and opt in to wheel
events with `gfx_ui_wheel_input(window,true)`. Native `gfx_ui_poll` or
`gfx_ui_wait` routes scrolling automatically to the innermost visible
scroll column under the wheel event. Any unused pixel delta bubbles to
outer columns, with a single re-layout per wheel event. Ordered later
clicks use the new geometry. Query `gfx_ui_scroll_info` to synchronize
application controls.

Raw `gfx_poll` and synthetic `gfx_ui_dispatch_events` use the existing
four-field event shape for other actions; wheel action 26 has
`[26,x,y,"",delta_pixels]`, positive for scrolling down, signed
-4096..4096. Native clipboard actions remain unavailable to synthetic
maps. SDL2 normalizes flipped direction and uses 48 pixels per notch
(precise vertical wheel amounts on SDL 2.0.18+); sub-half-pixel amounts
round to zero. SDL 2.26+ supplies event-time pointer coordinates. Older
runtimes use the last preceding mouse event or the poll snapshot.
Horizontal wheel input is not routed by this vertical scroll API.

### Virtual rows for large lists

A scrollable column can expose up to 1,000,000 fixed-height logical rows while
retaining only a small, caller-owned pool of actual child nodes. Configure
`gfx_ui_virtual_rows(tree,column,count,row_height)` after enabling scrolling;
row height is 1..4096 pixels, the column gap is included in the logical
extent, and the total extent is bounded to `max_ui_geometry/2` pixels. Each
direct child is a reusable row slot in insertion order; its descendants keep
normal layout. Slot height is fixed; a child minimum does not add to extent.
Virtual columns cannot contain another virtual column, although ordinary
nested scroll columns remain supported. `gfx_ui_virtual_rows(tree,column,0,0)`
clears virtualization. Configure/layout again when count or row height changes.

After layout or a scroll:

1. Consume any activation events from the current slot bindings. Query
   `gfx_ui_virtual_index(tree,column,node)` to map a slot or descendant to its
   current logical index (`-1` outside the list or past the end).
2. Query `gfx_ui_virtual_range(tree,column)` for `[first,end)` candidate rows
   covering the padded viewport (including a possible partly clipped row/gap).
3. Call `gfx_ui_virtual_start(tree,column,first)` to rebind slot 0 and move
   subsequent slots consecutively; slots after the logical end become inactive.
4. Update the retained widgets with the backing model's data at those indexes,
   including any checked/enabled/edit state, then render. Allocate a pool large
   enough for the largest expected viewport, with optional overscan. Rebinding
   clears focus inside the recycled column; focus outside is retained.

Scrolling does not silently reassign slots: old bound items remain bound and are
clipped if they leave view, so a wheel followed by a click in the same event
batch cannot activate an unrelated newly recycled item. The application consumes
old events **before** rebinding. Only the pool's nodes, widgets and a sparse
virtual-column record are retained; logical count does not allocate per-row
storage. `scroll_capacity_bytes` includes that optional metadata. Run `raven --vm examples/graphics/ui_virtual_rows_preview.rvn` for a
headless one-million-record preview. For a runnable window with event waiting,
selection and scrollbar/wheel input, run `raven run examples/graphics/ui_virtual_rows_window.rvn`.
The `stdlib/graphics` helpers `graphics_ui_virtual_list`,
`graphics_ui_virtual_refresh(list,bind_row,force=false)` and
`graphics_ui_virtual_activation(list,node)` manage a reusable button-row pool.
The binder receives `(tree,slot,logical_index)` and updates the row data;
force a refresh if data changes without scrolling. A too-small pool reports
an error instead of silently leaving rows unbound; a failed binder or a
viewport resize exceeding the pool capacity disables all slots and
invalidates the cached binding. Resize to a supported viewport or rebuild
with a larger pool, then refresh before accepting input. Binders update row data without polling input.
Consume activation events before refresh, as in the window example.
The helper owns its consecutive stable slot array; do not reorder or
replace those slots or reconfigure its column using the low-level API.
Refresh resolves the first actual logical index once and binds in linear
pool order rather than repeatedly scanning prior sibling slots.

For keyboard navigation or programmatic selection, call
`gfx_ui_virtual_scroll_to(tree,column,index,alignment)` (or
`graphics_ui_virtual_scroll_to(list,index,alignment="nearest")`).
It accepts a zero-based logical row, even when there is no slot bound to it.
Alignment is `nearest`, `start`, `center` or `end`, clamped to the padded
column's scroll extent. Nearest leaves a row already visible unchanged;
an oversized row is aligned to expose the nearest possible full viewport.
The function changes only the column's offset, not the slot binding or
application selection. Consume old events and refresh the pool before the
next poll/render. Use ordinary ancestor reveal separately when needed.
For changing data models, `graphics_ui_virtual_reconfigure(list,count,row_height)`
updates the logical dimensions and disables the reusable slots until
the subsequent layout and refresh. No extra row widgets are allocated.
Call `graphics_ui_virtual_focus(list,index,bind_row,alignment="nearest")`
to scroll, update the current bindings and focus a logical row without
activating it. The result reports whether that row actually has focus;
disabled or unavailable rows return false. Query
`graphics_ui_virtual_focused_index(list)` for the zero-based index or -1.
Consume previous events first. The sample window supports Home, End, Up and
Down, and normal keyboard activation remains a separate event.


The
`ui_virtual_rows_bench` target compares a 1,000-row retained list with a small
pool using identical pixel output and reports a separate 1,000,000-row extent
with the same pool. Software timings and tree allocations are not desktop FPS
or process RSS.


Try `raven --vm examples/graphics/ui_scroll_preview.rvn` for a clipped
scrolling list preview, or `raven run examples/graphics/ui_scroll_window.rvn`
for an interactive wheel-driven list.

### Optional vertical scrollbars

Call `gfx_ui_scrollbar(tree,column,true)` after enabling a scrollable
column, before layout. When content overflows, a narrow gutter (up to 12
pixels) is reserved on the right of the padded viewport; children do not
paint or receive clicks in it. No gutter or bar is drawn when all content
fits. The thumb is proportional to visible content, with a minimum size
of eight pixels where space permits. Track clicks page by the viewport
height; dragging the thumb maps to the full pixel scroll range. Clicking
a bar does not activate controls beneath it.

`gfx_ui_scrollbar_info(tree,column)` returns
`[track_x,track_y,track_width,track_height,thumb_x,thumb_y,thumb_width,thumb_height]`
in viewport coordinates, before ancestor clipping, or eight zeros when no
scrollbar gutter is allocated. A clipped bar can have nonzero raw geometry.
Scrolling or resizing recomputes this geometry. Press,
move, and release are routed in order, with a lost release, pointer
cancel, wheel/keyboard action or external layout invalidating capture.
Enable `gfx_ui_input(window,true)` and `gfx_ui_drag_input(window,true)`
for native dragging; wheel input remains separately opt-in. Legacy
pointer snapshots support track paging but not dragging. A clipped
nested bar only accepts presses in its visible region.

Run `raven run examples/graphics/ui_scrollbar_window.rvn` for an
interactive list, or `raven --vm examples/graphics/ui_scrollbar_preview.rvn`
for a deterministic software-rendered preview.

### Reveal a retained node

After layout, `gfx_ui_reveal(tree,node)` brings a node into view through
its scrollable ancestors. For a node that fits a viewport it makes the
smallest necessary pixel offset change; if the visible fragment is taller
than a viewport it aligns the top as far as the scroll limits allow.
Inner viewports are handled before outer ones. The operation clips the
target fragment through intervening ancestors (including padded scroll
content and reserved scrollbar gutters), then applies the feasible offsets
together in **one** layout pass. It returns true only if an offset changed.

A target that is completely clipped by non-scrollable geometry or a
zero-sized viewport cannot be revealed; the previous offsets are retained.
Partially clipped or oversized targets are revealed as far as these
constraints permit. An already visible, fitting target needs no re-layout.
Revealing a node does not itself focus or activate the widget; subsequent
ordered input uses the new geometry.

Try `raven --vm examples/graphics/ui_reveal_preview.rvn` to jump to an
offscreen item in a retained list.

For wide trees with many scrollable siblings, wheel and scrollbar hit
routing reuses the retained hit index and walks only the containing
ancestor path. Small trees retain their linear route, and unusually deep
paths use a bounded walk plus reverse scan. This requires no additional
per-node or per-scroll storage and keeps nested scrolling semantics.

### Keyboard navigation through scrollable controls

Set keyboard focus explicitly with `gfx_ui_set_focus(tree,node,reveal)`, where
`node=-1` clears focus and `reveal=true` may scroll a feasible enabled control
into view. The call requires a completed layout, never activates controls, and
returns true only if focus or scroll offsets actually change. An unavailable
target leaves the current focus and viewport unchanged. Use
`gfx_ui_focused(tree)` to query the focused node (or -1 when none is visible).
Changing focus cancels pointer capture, preserves text and selection, and
invalidates only the old and new controls when no layout change is needed.

Opt in with `gfx_ui_focus_reveal(tree,true)` to include offscreen enabled
buttons, checkboxes, text fields and sliders in the existing Tab/Shift+Tab
order. Traversal skips controls that cannot be revealed, scrolls the chosen
control using the same one-layout reveal operation, and then focuses it.
Later events in an ordered batch (including activation and text edits)
target the newly focused control. Existing focus traversal remains
visible-only when this option is disabled.

### UI with the optional native C++ backend

With a source-built Raven and a matching host compiler and core library,
`ravenc -O --c-backend` supports retained layouts, controls, scrolling,
keyboard focus reveal, programmatic focus, text-field placeholders, state
setters, collapsed subtrees, live image views including atlas regions, software rendering to canvases and synthetic ordered input. Shared builtins retain the same runtime validation; only
referenced builtin bindings are generated. For example, compile
`examples/graphics/ui_focus_reveal_preview.rvn` using that command and
run the resulting executable to produce an identical headless preview.
The same source-built backend also supports fixed and responsive SDL2
windows, native pointer/wheel/keyboard/text input, presentation and bounded
UI waiting through the shared runtime. Use `gfx_open_resizable` and native
`gfx_ui_wait`/`gfx_ui_poll` for automatic layout on size changes. For
scalable text, the same optional font loading, Unicode shaping and visual
caret behavior apply when FreeType, HarfBuzz and FriBidi are available;
bitmap fallback remains available without them. Try
`examples/graphics/ui_visual_caret_preview.rvn` or
`examples/graphics/ui_responsive_window.rvn`. Use the interpreter or VM
for native clipboard binding. The C++ backend compiles trusted source,
not a sandboxed execution environment.

### Stable sibling ordering and custom keyboard navigation

`gfx_ui_reorder(tree,node,before)` inserts a node before another sibling;
pass -1 to move it to the end. The root and direct virtual-row pool slots
cannot be reordered. Node IDs, widget values, radio groups, and the current
focus remain stable; call `gfx_ui_layout` before rendering/input after a
change. A control that collapses to empty geometry during layout loses
keyboard focus and hover; expanding it again does not restore them. Focus
on a still-interactive control survives ordinary responsive relayout.
Normal layout retains its compact parent-before-child storage.

`gfx_ui_tab_order(tree,[ids...])` selects an explicit Tab traversal subset.
Empty restores creation-order traversal and releases the optional vector.
IDs need not have configured widgets yet; disabled, hidden, absent and
non-focusable widgets are skipped, with normal opt-in scroll reveal.
Duplicates or invalid IDs are rejected before mutation. Pointer navigation
and radio-group arrow navigation retain their own semantics.
`gfx_ui_stats(tree).tab_order_capacity_bytes` reports extra retained storage
(0 for ordinary trees). See `examples/graphics/ui_reorder_preview.rvn`.

### Child alignment inside row, column and grid layouts

The optional final two fields of a layout spec are horizontal and vertical
alignment: `"stretch"` (the default), `"start"`, `"center"`, or `"end"`.
Rows honor vertical alignment; columns honor horizontal alignment; grids
honor both axes inside each allocated cell. The main-axis extent of row
and column children still follows minimum size and stretch weight. A
non-stretched child uses its measured size, capped by the allocated area.

For example, `["leaf",80,30,1,0,0,"stretch","center"]` centers a
30-pixel-tall child in a row. A grid spec has its column count before the
optional x/y fields. `gfx_ui_set_alignment(tree,node,x,y)` updates only
alignment and makes the layout dirty when changed. There is no per-node
memory increase: specs remain 24 bytes and retained nodes 64 bytes. Wide
grids with aligned children store sparse cell-track endpoints for binary
hit search instead of assuming every widget fills its cell; clearing
alignment releases that extra storage. See `examples/graphics/ui_child_alignment_preview.rvn`.

### Bulk numeric updates for dashboards

`gfx_ui_set_numbers(tree, [[node, value], ...])` updates sliders and progress
indicators under one retained-tree lock, without relayout or a per-widget
Raven call. Up to 8192 updates are accepted, each value in 0..1000. All
entries are validated before mutation; duplicates apply in array order. The
return value counts changed assignments, including repeated changes to the
same node. Empty/unchanged batches return zero and do not repaint. Existing
damage repaint and widget state rules still apply. Ascending adjacent widget
IDs use a sequential lookup, and no extra retained per-widget storage is needed.

### Tab strips and page navigation

The native widget kind `"tab"` is focusable, checkable and exclusive among
radio/tab siblings. It shares selection and arrow/Home/End navigation with
radio buttons, but paints an accent underline rather than a circle (selected
tab background uses the panel theme color). Keep strips in their own row if
other controls use separate radio groups. Tab/Space/Enter and ordered
activation events work without special handling.

`import "stdlib/graphics"` and `graphics_ui_tabs_create(tree,labels,parent)` creates a
native tab strip and page columns in the caller-owned column. Accepts
1..16 nonempty labels of up to 64 bytes; use `tabs.tree`, `tabs.pages[index]`,
`tabs.active`, and `tabs.buttons[index]` to build or inspect the page content.
`graphics_ui_tabs_select(tabs,index)` changes the page while retaining its
widgets and values; hidden page geometry takes no layout space.
`graphics_ui_tabs_dispatch(tabs,event)` consumes the last matching activated
tab in an ordered event result or a legacy summary and returns whether the
active page changed. As with other visibility changes, call layout again
after selection and before geometry queries or render. The caller owns the tree; close it when finished with `gfx_ui_close(tabs.tree)`. No per-node paint storage increase.

### Collapsible sections and disclosure controls

The native widget kind `"disclosure"` is an independent checkable header
that paints a right-pointing triangle when closed and a downward triangle
when open. Pointer, Space and Enter toggle its checked state. It is
focusable, supports disabling and does not join radio or tab groups.
The indicator is clipped with the rest of the retained widget, and
does not enlarge ordinary paint records.

`graphics_ui_disclosure_create(tree,parent,label,expanded)` adds a header
and body column in a caller-owned layout. Populate `section.body`.
`graphics_ui_disclosure_set(section,expanded)` updates the header and
body visibility, retaining the child widgets and their values.
`graphics_ui_disclosure_dispatch(section,event)` synchronizes body
visibility after an ordered or legacy activation; multiple activations
use final native checked state. Layout again before querying geometry or
rendering after visibility changes. A hidden body does not occupy layout
space or keyboard focus; the caller still owns the tree.

### Integer spin box

A leaf widget with kind `"spinbox"` is an integer stepper using the existing numeric range 0..1000. Configure it with `gfx_ui_widget(tree,node,["spinbox","Quantity",true,false,"center"])`, `gfx_ui_set_number`, `gfx_ui_number` or the validated ordered `gfx_ui_set_numbers` batch. Click the minus/plus buttons or use Left/Right (one unit), modified arrows/Page actions (ten units), Home/End (bounds). The numeric value is visible even in a compact row; a label appears above it when height permits. Disabled controls and endpoint clicks do not change state, and pointer movement does not repeat a click. Ordered dispatch emits numeric changes, not button activations. Focus, retained damage and clipping work as for sliders; this is a software widget, not system accessibility integration.

### Switch controls

The `switch` widget is an independent two-state control for settings. Use `gfx_ui_widget(tree,node,["switch","Notifications",true,false])`, or `graphics_ui_switch`. It shares the checked-state API and ordered activation events with checkboxes: pointer activation, Tab and keyboard activation, programmatic checked state, disabled behavior, focus reveal and clipping. Its bounded integer capsule/thumb paint uses the thumb's position as well as color, without a new widget or paint allocation. A switch does not participate in radio groups. This is a retained software control, not an OS accessibility integration.

### Ordered checked-state batches

`gfx_ui_set_checks(tree,[[node,checked],...])` applies up to 8192 checkbox, switch, disclosure, radio or tab assignments under one retained-tree lock. All input is validated before any widget changes. Duplicate targets and exclusive peers use the same sequential semantics as repeated `gfx_ui_set_checked`: choosing a radio/tab clears its selected sibling; the return value counts changed requested assignments, not implicitly cleared peers. Programmatic assignments do not emit input activations. The script checked/numeric batch adapters copy each array level under its container lock, then release it before interpreting the child, and handle invalid/aliased rows without recursive locking.

### Sparse widget palettes

`gfx_ui_style(tree,node,[normal,hover,focus,disabled,foreground,accent])` overrides an individual widget's RGB colors. Each slot is either `[r,g,b]` or nil to inherit the corresponding tree theme color. Passing nil (or six nils) clears the override; the function returns whether retained state changed. Normal is the ordinary background (for labels only foreground is painted); hover, focus and disabled keep the existing state priority. Unspecified colors continue to track later tree theme changes. This is paint-only: layout, focus, values and activation are unchanged. The optional sorted style table has no per-widget allocation for the default case, frees its capacity when the last override clears, and is accounted for in `gfx_ui_stats` via `styled_widgets` and `style_capacity_bytes`. Style changes use retained damage rather than forcing full layout.


### Updating retained labels and availability

Use `gfx_ui_set_label(tree,node,text)` or
`gfx_ui_set_labels(tree,[[node,text],...])` to change display labels
without replacing widget configuration. Check state, selection, numeric
values, focus, and style are preserved. Text fields use `gfx_ui_set_value`;
image widgets have no label. Labels retain the 256-byte limit.

`gfx_ui_set_enabled_many(tree,[[node,enabled],...])` applies ordered
availability assignments, preserving the established single-widget behavior
(including clearing focus, hover or drag when disabled). Both batches
validate all targets and input before mutation, accept at most 8192
assignments, and return the number of changed assignments. Duplicates apply
in order; unchanged assignments do not repaint. Both operate under one
retained-tree lock and use paint-only damage without adding retained storage.


### Responsive layout transactions

`gfx_ui_set_layouts(tree,[[node,spec-or-nil,shown-or-nil],...])` applies
up to 8192 ordered node assignments under one retained-tree lock. Nil leaves
the corresponding spec or own-visibility unchanged. It validates every
target and complete spec against the existing topology, widget and scroll
model before changing any node. Duplicate targets apply in input order and
the returned count is the number of rows that changed either property.
No layout occurs in the batch; call `gfx_ui_layout` once with the new
viewport before geometry or rendering. Widget values, styles, IDs and
topology are retained. Hidden focus is cleared by layout as usual. Use
this to switch an editor between narrow column and wide row layouts or
filter panels while preserving their state.

### Optional rounded widget backgrounds

`gfx_ui_corner_radius(tree,node,radius)` (helper
`graphics_ui_corner_radius`) applies a 0..64 pixel corner radius
to a filled panel/control's background and focus border. Radius
clamps to half the rendered shorter side, uses the same 4x4
antialias coverage as graphics rounded rectangles, and does not
change layout, hit testing, text or image clipping. Labels and
images are not rounded. Setting radius zero clears it; setting
a new full six-color style also resets the radius, so apply corner
radius after palette updates. This is a sparse style and paint
record; ordinary `UiPaint` records are unchanged and default
styles allocate no rounded paint buffer. `rounded_paint_capacity_bytes`
in UI stats reports its reserved paint storage. Damage repaint
respects ancestor scroll scissors and clips without drawing outside
the dirty region.

### Optional widget borders

`gfx_ui_border(tree,node,width,[r,g,b])` (helper
`graphics_ui_border`) sets a sparse 0..64 pixel visual inner border
on a filled panel/control. Width zero clears it; a new full
six-color palette resets both radius and border. The border follows
the rounded geometry and clipping; focus changes the edge color to
the accent while retaining its width. A thick border consumes the
background if no inner area remains. It does not change text layout,
hit testing or widget dimensions; reserve padding where needed.
Labels and images are not bordered. Default `UiPaint` remains
unchanged; sparse shape storage is released when the last radius
and border are removed.

### Explicit multiline paragraphs

Use `gfx_ui_widget(tree,node,["paragraph",text,true,false,"left"])`
or `graphics_ui_paragraph(tree,node,text,alignment)` on a leaf for a
read-only multiline description, report or help text. Lines are split
on LF or CRLF, including empty lines, and painted top-aligned with
independent left/center/right alignment per line. The optional selected
font shapes each line independently, including bidirectional text;
without a font the bitmap fallback is used. The text must be valid
UTF-8 with at most 256 bytes and 64 explicit lines. Text outside the
fixed widget bounds is clipped; there is no automatic line wrapping
or intrinsic height calculation. Updates through existing label APIs
are supported and validate before mutation. Paragraphs are not focusable,
do not fill their background, and have a `paragraph` accessibility
role. The existing label's single-line/legacy multiline behavior
is unchanged. Paint commands retain their original compact layout.

`wrapped_paragraph` is an opt-in variant of `paragraph` that wraps
within the fixed widget width. It measures complete candidate lines
using the selected font or bitmap metrics, prefers standalone ASCII
spaces as soft-break opportunities, and breaks long words only at
Unicode grapheme boundaries. Spaces at soft breaks are omitted; explicit
LF/CRLF and empty lines are preserved. An oversized grapheme is
drawn once and clipped. Each logical wrapped line is shaped and
aligned independently. This is a conservative greedy wrap, not
full Unicode line-breaking (UAX #14) or automatic height negotiation.
Painting uses bounded text views with no extra persistent line storage
and retains the compact UiPaint layout. Both paragraph types expose
the same read-only accessibility role.

The headless `examples/graphics/ui_wrapped_paragraph_preview.rvn`
demonstrates a two-card reading panel with wrapped paragraphs and
retained layout. Run it normally for an English bitmap fallback, or
set `RAVEN_TEST_FONT` to a local Unicode font path for the optional
Hebrew/Arabic shaped-font panel (FreeType, HarfBuzz and FriBidi required).
The output is `raven-ui-wrapped-paragraph.ppm` (800×450). The package
smoke test checks the bitmap path and, when configured for shaping,
the shaped path across interpreter, serialized VM and standalone.

### Inline choice control

The `stdlib/graphics` helper
`graphics_ui_choice_create(tree,parent,label,labels,selected=0,close_on_select=true)`
combines a disclosure header with a native exclusive radio group. It
accepts 1..32 options (each 1..64 bytes) and a zero-based initial
index. It owns a copy of the supplied labels and returns stable
group/header/body/option IDs in its state. Unlike a platform combo box,
the options expand **inline** in the owning layout; there is no popup
window or overlay.

Use `graphics_ui_choice_value(choice)` for the selected label,
`graphics_ui_choice_select(choice,index,close=false)` to set an
option, `graphics_ui_choice_set_open(choice,open)` to toggle the body,
and `graphics_ui_choice_dispatch(choice,event)` on the original
ordered UI dispatch result. It respects activation order and can
close after selection (including keyboard selection), restoring focus
to the header before hiding a focused option. Choose
`close_on_select=false` if options should remain open for keyboard
navigation. Like other disclosure helpers, dispatch before changing
other visibility and call `gfx_ui_layout` again after layout changes.
The returned boolean reports selection or open-state changes.

See `examples/graphics/ui_choice_preview.rvn` for a headless
preferences panel with a closed single selection and an expanded
language choice. The example uses the imported helper; package
tests cover source and standalone execution with the packaged stdlib.

### Image Studio comparison

Run `raven examples/graphics/ui_image_filter_preview.rvn` for a
752×436 retained preview comparing nearest and smooth rendering of
one original 32×32 transparent moon-and-cloud tile borrowed from an
atlas. The adjacent vivid atlas border remains outside both images;
the transparent colored texels demonstrate alpha-safe interpolation.
The script verifies an unchanged frame is not repainted, and the
runtime package checks identical images through source, serialized VM
and standalone routes.


Widget records, image regions, themes, edit rows and synthetic dispatch
input are read from coherent, bounded script container snapshots before
changing retained UI state. Required input map fields are copied together;
unrelated map entries are not copied. Nested event records are captured
individually, and all event/shape checks precede dispatch. This avoids
retaining raw iterators into caller-owned mutable arrays or maps.
