#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include "raven/value.hpp"

namespace raven::json {

// Standard JSON data, represented as Raven numbers, strings, arrays and maps.
// Finite numbers round-trip as doubles; objects use last value for duplicate
// names. The limits apply to one complete document.
inline constexpr std::size_t max_document_bytes=64u*1024u*1024u;
inline constexpr std::size_t max_nesting=256;
std::string encode(const Value& value);
Value decode(std::string_view source);

} // namespace raven::json
