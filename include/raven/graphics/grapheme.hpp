#pragma once
#include <cstddef>
#include <string_view>
#include <vector>

namespace raven::graphics::grapheme {

// Unicode 17 default extended grapheme clusters (UAX #29). Byte offsets
// include 0 and text.size(). Invalid UTF-8 throws when encountered.
std::vector<std::size_t> boundaries(std::string_view text);
// General string operations: linear count without allocating; bounded
// boundaries reject more than max_clusters rather than overallocating.
std::size_t count(std::string_view text);
// Half-open cluster indices; clamp to end and return empty for reversed
// ranges. Validates the entire UTF-8 string, including an unused suffix.
std::string_view slice(std::string_view text,std::size_t start,std::size_t end);
std::vector<std::size_t> bounded_boundaries(std::string_view text,std::size_t max_clusters);
// Strictly previous/next boundary, clamped to the line bounds. These
// operations scan bounded text without allocating any heap storage.
std::size_t previous(std::string_view text,std::size_t byte);
std::size_t next(std::string_view text,std::size_t byte);
std::size_t at_or_after(std::string_view text,std::size_t byte);

}
