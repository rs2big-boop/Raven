#pragma once

#include <charconv>
#include <cmath>
#include <locale>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>

namespace raven {
namespace detail {
template<class Float>
bool parse_decimal_fast(std::string_view text,Float& value){
    // Older supported C++ libraries may lack floating charconv overloads.
    if constexpr(requires{std::from_chars(text.data(),text.data()+text.size(),value,
                                          std::chars_format::general);}){
        const auto converted=std::from_chars(text.data(),text.data()+text.size(),value,
                                             std::chars_format::general);
        if(converted.ec==std::errc{}&&converted.ptr==text.data()+text.size())
            return std::isfinite(value);
    }
    return false;
}
} // namespace detail

// Callers validate the grammar first. On range failures the classic
// stream preserves the existing rounding of tiny values to signed zero;
// overflow and malformed/partial conversions are rejected.
inline std::optional<double> parse_finite_decimal(std::string_view text){
    if(text.empty())return std::nullopt;
    double value=0;
    if(detail::parse_decimal_fast(text,value))return value;
    std::istringstream converted{std::string(text)};
    converted.imbue(std::locale::classic());
    converted>>std::noskipws>>value;
    if(converted.fail()||!converted.eof()||!std::isfinite(value))return std::nullopt;
    return value;
}
} // namespace raven
