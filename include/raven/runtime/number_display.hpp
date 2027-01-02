#pragma once

#include "raven/runtime/decimal_parse.hpp"

#include <charconv>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <string>
#include <system_error>

namespace raven {
namespace detail {

// Compatibility for standard libraries without floating-point charconv.
// Find the first classic-locale decimal precision that round-trips.
inline std::string display_decimal_fallback(double value){
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    for(int p=1;p<=std::numeric_limits<double>::max_digits10;++p){
        stream.str("");
        stream.clear();
        stream<<std::setprecision(p)<<value;
        auto text=stream.str();
        const auto parsed=parse_finite_decimal(text);
        if(parsed&&*parsed==value)return text;
    }
    return stream.str();
}

template<class Float>
std::string display_decimal(Float value){
    char text[64];
    if constexpr(requires{std::to_chars(text,text+sizeof(text),value,std::chars_format::general);}){
        const auto result=std::to_chars(text,text+sizeof(text),value,std::chars_format::general);
        if(result.ec==std::errc{})return std::string(text,result.ptr);
    }
    return display_decimal_fallback(value);
}

} // namespace detail

// Human-facing decimal conversion must not collapse unequal finite doubles
// to the same text (also used by map keys), regardless of process locale.
inline std::string display_number(double value){
    if(std::isnan(value))return std::signbit(value)?"-nan":"nan";
    if(std::isinf(value))return std::signbit(value)?"-inf":"inf";
    // Retain the established decimal integer spelling through the unsigned
    // 64-bit magnitude range (including 2^63) and canonical zero.
    if(std::trunc(value)==value){
        if(value>=-9223372036854775808.0&&value<9223372036854775808.0)
            return std::to_string(static_cast<long long>(value));
        constexpr double unsigned_limit=18446744073709551616.0;
        if(value>=0&&value<unsigned_limit)
            return std::to_string(static_cast<unsigned long long>(value));
        if(value<0&&value>-unsigned_limit)
            return "-"+std::to_string(static_cast<unsigned long long>(-value));
    }
    return detail::display_decimal(value);
}

} // namespace raven
