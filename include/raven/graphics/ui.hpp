#pragma once

#include <cstddef>
#include <cstdint>

namespace raven::graphics::ui {

using TreeHandle = std::uint32_t;
using NodeId = std::uint32_t;
inline constexpr NodeId no_node=static_cast<NodeId>(-1);
inline constexpr std::size_t max_nodes=8192;
inline constexpr int max_dimension=4096;

enum class Direction { Leaf, Row, Column };
struct Spec {
    Direction direction=Direction::Leaf;
    int min_width=0,min_height=0;
    int weight=0,padding=0,gap=0;
    bool operator==(const Spec&) const = default;
};
struct Rect {
    int x=0,y=0,width=0,height=0;
    bool operator==(const Rect&) const = default;
};
struct Stats {
    std::size_t nodes,capacity_bytes;
    std::uint64_t layout_passes,cache_hits;
};

// Retained layout tree. Node IDs are stable until the tree is closed; root is 0.
TreeHandle create(Spec root);
NodeId add(TreeHandle, NodeId parent, Spec);
void set(TreeHandle, NodeId, Spec);
void close(TreeHandle);
// Returns true when recomputed, false on an unchanged cached layout.
bool layout(TreeHandle, int width, int height);
Rect rect(TreeHandle, NodeId);
NodeId hit(TreeHandle, int x, int y);
Stats stats(TreeHandle);

}
