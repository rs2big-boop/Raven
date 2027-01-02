#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace raven::encoding {

// Both input and output are bounded. Strings are byte sequences; embedded
// NUL and arbitrary non-UTF-8 bytes round-trip unchanged.
inline constexpr std::size_t max_binary_bytes=64u*1024u*1024u;
std::string base64_encode(std::string_view bytes);
std::string base64_decode(std::string_view text);
std::string hex_encode(std::string_view bytes);
std::string hex_decode(std::string_view text);

} // namespace raven::encoding
