#pragma once

#include <array>
#include <optional>
#include <span>
#include <vector>
#include <cstdint>
#include <utility>

namespace raven::physics {

using Vector = std::span<const double>;
struct Box {
    Vector min, max;
};

struct SweepHit {
    double time = 0;                  // fraction of requested displacement
    std::array<double,4> normal{};    // outward contact normal, first N entries
    double penetration = 0;           // movement needed to resolve an initial overlap
    bool started_overlapping = false;
};

// All vectors must have the same dimension (2, 3 or 4), finite components
// in +/-1e9, and each box must have positive extent on every axis.
bool aabb_overlap(Box a, Box b);      // strict interior overlap
// Broadphase: strict-overlap index pairs, lexicographically sorted.
// Fixed-size records avoid per-box allocation. The first N axes are used.
struct AabbBounds {std::array<double,4> min{},max{};};
using OverlapPair=std::pair<std::uint32_t,std::uint32_t>;
inline constexpr std::size_t max_aabb_boxes=65536,max_aabb_pairs=262144;
inline constexpr std::uint64_t max_aabb_candidates=16ull*1024*1024;
std::vector<OverlapPair> aabb_pairs(std::span<const AabbBounds>,std::size_t dimensions);
bool sphere_overlap(Vector a, double radius_a, Vector b, double radius_b); // inclusive contact
// Move a by delta against static b. A pure grazing contact is not blocking.
// Starting interior overlap reports t=0 with a minimum translation axis.
std::optional<SweepHit> sweep_aabb(Box a, Vector delta, Box b);
struct IndexedSweepHit {std::size_t index;SweepHit hit;};
// Earliest hit against up to 65536 static boxes; ties favor input order.
// All boxes are validated, even if an earlier contact was found.
std::optional<IndexedSweepHit> sweep_aabb_first(Box a,Vector delta,std::span<const AabbBounds> obstacles);
// Swept circles/spheres/4D balls; contact normals are radial. Pure tangency
// and a pair of zero-radius points do not block.
std::optional<SweepHit> sweep_sphere(Vector a,double radius_a,Vector delta,Vector b,double radius_b);
// Remove/reflect inward velocity along the contact normal; no friction.
std::vector<double> bounce(Vector velocity, Vector normal, double restitution);

}
