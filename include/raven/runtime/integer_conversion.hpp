#pragma once
#include <cmath>
#include <cstdint>
#include <optional>
#include <numeric>

namespace raven {

// A double can represent -2^63 exactly, but rounds INT64_MAX to +2^63.
// Check the half-open range before truncating/casting to avoid undefined
// behavior on infinities, NaNs and large finite values.
inline std::optional<std::int64_t> truncate_i64(double number) noexcept {
    constexpr double lower=-9223372036854775808.0;
    constexpr double upper= 9223372036854775808.0;
    if(!std::isfinite(number)||number<lower||number>=upper)return std::nullopt;
    return static_cast<std::int64_t>(number);
}

// Magnitudes of signed integers include 2^63. Unsigned subtraction handles
// INT64_MIN without ever negating that signed value.
inline constexpr std::uint64_t i64_magnitude(std::int64_t value) noexcept {
    const auto bits=static_cast<std::uint64_t>(value);
    return value<0?std::uint64_t{0}-bits:bits;
}

inline constexpr std::uint64_t max_i64_magnitude=std::uint64_t{1}<<63;
inline std::uint64_t gcd_i64(std::int64_t a,std::int64_t b) noexcept {
    return std::gcd(i64_magnitude(a),i64_magnitude(b));
}

// Divide by the gcd before multiplying, and check the remaining product
// without overflow. The nonnegative result is bounded by 2^63, including
// the magnitude of the most negative accepted input.
inline std::optional<std::uint64_t> lcm_i64(std::int64_t a,std::int64_t b) noexcept {
    const auto x=i64_magnitude(a),y=i64_magnitude(b);
    if(!x||!y)return std::uint64_t{0};
    const auto quotient=x/std::gcd(x,y);
    if(quotient>max_i64_magnitude/y)return std::nullopt;
    return quotient*y;
}
} // namespace raven
