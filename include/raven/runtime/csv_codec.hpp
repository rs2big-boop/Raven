#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include "raven/value.hpp"

namespace raven::csv {

// Comma separated records. Byte-preserving fields, standard double quote
// escaping, LF/CRLF/CR records, and no implicit type inference.
inline constexpr std::size_t max_document_bytes=64u*1024u*1024u;
inline constexpr std::size_t max_fields=1000000;
Value decode(std::string_view source);
std::string encode(const Value& records);

} // namespace raven::csv
