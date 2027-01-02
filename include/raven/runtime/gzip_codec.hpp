#pragma once
#include <cstddef>
#include <string>
#include <string_view>

namespace raven::gzip {
inline constexpr std::size_t max_bytes=64u*1024u*1024u;
bool available();
// Single RFC 1952 member, bounded input/output. Throws without partial output.
std::string compress(std::string_view input,int level=6);
std::string decompress(std::string_view input,std::size_t limit=max_bytes);
}
