# Raven Physics: collision foundation

These headless builtins work for 2D, 3D and mathematical 4D vectors without
an SDL2 window. They provide continuous collision queries and velocity
response for game logic, not a complete rigid-body simulator.

| Builtin | Result |
| --- | --- |
| `phys_aabb_overlap(minA,maxA,minB,maxB)` | True when the axis-aligned boxes have positive interior overlap (touching faces are not overlap). |
| `phys_aabb_pairs(boxes)` | Sorted unique zero-based index pairs of strictly overlapping boxes. |
| `phys_sphere_overlap(centerA,radiusA,centerB,radiusB)` | True when circles, spheres or four-dimensional balls intersect or touch. |
| `phys_sweep_aabb(minA,maxA,delta,minB,maxB)` | First blocking contact as a map, or nil if there is none. |
| `phys_sweep_sphere(centerA,radiusA,delta,centerB,radiusB)` | First blocking contact of a moving circle, sphere or 4D ball with a static one. |
| `phys_bounce(velocity,normal,restitution)` | Velocity after removing/reflecting the inward normal component. |

Use arrays of matching length 2, 3 or 4. Components must be finite and within
±1e9, box minimums must be strictly less than maximums on each axis, radii
must be 0..1e9. A sweep moves A by the displacement `delta` against static B
(or use relative displacement for two moving boxes). A thin obstacle
cannot be skipped just because the final position lies on the other side.

The result contains:
- `time`: fraction 0..1 of the requested displacement.
- `normal`: outward unit contact normal (axis for boxes, radial for balls).
- `penetration`: minimum separation distance for a shape that starts inside.
- `started_overlapping`: distinguishes initial interior overlap from a sweep hit.

Touching faces that move into each other block at time zero; moving away,
tangential sliding along a touching face and an instantaneous corner graze
do not block. At simultaneous contacts the lowest axis wins. A caller
handling multiple obstacles must choose the earliest contact, resolve it,
and consider remaining movement; starting overlap is reported even when
the requested motion would move away, so callers can resolve it explicitly.

`phys_bounce` normalizes a nonzero normal. Restitution 0 removes inward
velocity; restitution 1 reflects it elastically. Tangential velocity is
unchanged. This is a single collision response, not a force, friction or
mass model. As with floating-point geometry, extremely small distances at
large coordinates can lose precision.

```
let hit=phys_sweep_aabb([0,0],[1,1],[10,0],[5,0],[5.1,1]);
println(hit.time);   // 0.4
println(hit.normal); // [-1, 0]
println(phys_bounce([10,0],hit.normal,0.5)); // [-5, 0]
```

```sh
raven --vm examples/graphics/physics_bounce.rvn
# deterministic render, prints number of bounces and a W-axis sweep
raven --vm examples/graphics/physics_drop_window.rvn
# SDL2 display; use arrows, Space, Escape
```

The demos use fixed time steps and explicit gravity/velocity updates in Raven.
For many entities, `phys_aabb_pairs([[minA,maxA],[minB,maxB],...])`
uses an adaptive sweep axis, sorts intervals, and filters candidates on
the remaining axes for exact strict interior overlap. All input boxes
are validated first (same 2D, 3D or 4D dimension), and result pairs are
unique and lexicographically ordered by original zero-based indices.
Touching edges do not count. Inputs are bounded to 65,536 boxes,
16,777,216 one-axis candidates and 262,144 returned pairs; overly dense
scenes throw rather than allocate unbounded output. This is an
instantaneous broadphase; for swept collision candidates expand
bounds by the motion and perform the appropriate narrow-phase sweep.
The engine still needs dynamic multi-body constraints, friction,
angular inertia and contact manifolds for full rigid-body simulation.

Run `raven --vm examples/graphics/physics_broadphase_preview.rvn` for
a visual example (red boxes overlap; blue are isolated).
The builtins work in the interpreter, Corvus and embedded standalone
runtime; the optional C++ AOT backend does not yet expose these builtins.


Swept balls report initial strict overlap at time zero, with penetration
equal to the sum of radii minus the distance between centers. Coincident
centers use the negative first axis as a deterministic separating normal.
Touching surfaces block only while moving inward; pure tangency and two
zero-radius points do not block. Use the normal with `phys_bounce` for
continuous circle/sphere/4D-ball motion. A zero-radius point may still enter
a positive-radius ball.
