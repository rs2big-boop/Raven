#pragma once
#include <cctype>
#include <string>
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#endif

namespace raven::text {
template<bool Upper>
std::string convert_case(std::string s) {
    auto convert = [](unsigned char c) {
        return static_cast<char>(Upper ? std::toupper(c) : std::tolower(c));
    };
    size_t i = 0;
#if defined(__SSE2__) || defined(_M_X64)
    // Keep locale-dependent byte semantics, including high bytes and NUL.
    constexpr int first = Upper ? 'a' : 'A';
    constexpr int last = Upper ? 'z' : 'Z';
    bool compatible = s.size() >= 1024;
    for (int c = 0; compatible && c < 256; ++c) {
        int expected = c >= first && c <= last ? c ^ 32 : c;
        compatible = static_cast<unsigned char>(convert(c)) == expected;
    }
    if (compatible) {
        const auto lo = _mm_set1_epi8(first - 1);
        const auto hi = _mm_set1_epi8(last + 1);
        for (; s.size() - i >= 16; i += 16) {
            auto* ptr = reinterpret_cast<__m128i*>(s.data() + i);
            auto bytes = _mm_loadu_si128(ptr);
            auto mask = _mm_and_si128(_mm_cmpgt_epi8(bytes, lo), _mm_cmpgt_epi8(hi, bytes));
            _mm_storeu_si128(ptr, _mm_xor_si128(bytes, _mm_and_si128(mask, _mm_set1_epi8(32))));
        }
    }
#endif
    for (; i < s.size(); ++i) s[i] = convert(static_cast<unsigned char>(s[i]));
    return s;
}

inline std::string replace_all(const std::string& input, const std::string& from,
                               const std::string& to) {
    if (from.empty() || from == to) return input;
    auto match = input.find(from);
    if (match == std::string::npos) return input;
    std::string result;
    result.reserve(input.size());
    size_t cursor = 0;
    do {
        result.append(input, cursor, match - cursor);
        result.append(to);
        cursor = match + from.size();
        match = input.find(from, cursor);
    } while (match != std::string::npos);
    result.append(input, cursor, std::string::npos);
    return result;
}
}
