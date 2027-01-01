# Raven UI (early native layout foundation)

Raven UI is an experimental application-toolkit layer built on Raven Graphics.
It is not a complete Qt replacement: native platform widgets, text editing,
accessibility, focus navigation, style cascades, signals, GPU rendering and
multiple windows are future work. The initial retained layout engine is
headless, dependency-free and usable from the interpreter and Corvus VM.

A tree persists across frames. Node IDs remain stable until the tree is
closed. Its root is node 0. Nodes use a contiguous vector with intrusive
child/sibling links instead of allocating a child list per widget. Layout
uses two iterative passes (measure and place), no recursion or temporary
per-frame arrays. Calling layout again with the same size and an unchanged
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

| Function | Result |
| --- | --- |
| `gfx_ui_create(spec)` | Tree handle; root node 0 |
| `gfx_ui_add(tree,parent,spec)` | New node ID |
| `gfx_ui_set(tree,node,spec)` | Change spec, invalidate layout if different |
| `gfx_ui_layout(tree,width,height)` | true if recomputed, false if cached |
| `gfx_ui_rect(tree,node)` | [x,y,width,height] after layout |
| `gfx_ui_hit(tree,x,y)` | Deepest node at the point, -1 outside |
| `gfx_ui_stats(tree)` | nodes, capacity_bytes, layout_passes, cache_hits |
| `gfx_ui_close(tree)` | Release tree and all nodes |

Rect and hit queries reject dirty layout. viewport width/height can be
0–4096; up to 8,192 nodes per tree, 64 trees and 32,768 live nodes across
trees. Explicitly close trees when the application no longer needs them.
`capacity_bytes` measures the reserved contiguous node storage, not
total process memory, allocator metadata, canvas storage or other objects.
The public API serializes access with a registry mutex; this is not a
multithreaded native widget system. Hit testing is currently linear.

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
