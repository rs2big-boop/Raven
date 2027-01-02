#pragma once

#include "raven/runtime/decimal_parse.hpp"
#include "raven/runtime/integer_conversion.hpp"
#include "raven/value.hpp"

#include <charconv>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

namespace raven {
namespace detail {

inline bool numeric_space(char c){return c==' '||c=='\t'||c=='\r'||c=='\n'||c=='\v'||c=='\f';}
inline bool numeric_digit(char c){return c>='0'&&c<='9';}
inline std::optional<std::string_view> normalize_numeric_text(std::string_view text,std::string& storage){
    while(!text.empty()&&numeric_space(text.front()))text.remove_prefix(1);
    while(!text.empty()&&numeric_space(text.back()))text.remove_suffix(1);
    if(text.empty())return std::nullopt;
    if(text.find('_')!=std::string_view::npos){
        storage.reserve(text.size());
        for(std::size_t i=0;i<text.size();++i){
            if(text[i]!='_'){storage.push_back(text[i]);continue;}
            if(i==0||i+1==text.size()||!numeric_digit(text[i-1])||!numeric_digit(text[i+1]))
                return std::nullopt;
        }
        text=storage;
    }
    // Floating and integer charconv accept a minus but not a leading plus.
    if(text.front()=='+'){
        text.remove_prefix(1);
        if(text.empty()||text.front()=='+'||text.front()=='-')return std::nullopt;
    }
    return text;
}
inline bool numeric_ascii_equal(std::string_view text,std::string_view lower){
    if(text.size()!=lower.size())return false;
    for(std::size_t i=0;i<text.size();++i){
        const char c=text[i];
        if((c>='A'&&c<='Z'?static_cast<char>(c+'a'-'A'):c)!=lower[i])return false;
    }
    return true;
}
inline std::optional<double> parse_normalized_number(std::string_view text){
    // Preserve previously accepted explicit IEEE special values.
    auto word=text;
    const bool negative=word.front()=='-';
    if(negative)word.remove_prefix(1);
    if(numeric_ascii_equal(word,"nan"))return std::copysign(std::numeric_limits<double>::quiet_NaN(),negative?-1.0:1.0);
    if(numeric_ascii_equal(word,"inf")||numeric_ascii_equal(word,"infinity"))
        return negative?-std::numeric_limits<double>::infinity():std::numeric_limits<double>::infinity();
    return parse_finite_decimal(text);
}
} // namespace detail

// Require the entire trimmed string, not a locale-dependent numeric prefix.
inline std::optional<double> parse_number_text(std::string_view text){
    std::string storage;
    const auto normalized=detail::normalize_numeric_text(text,storage);
    return normalized?detail::parse_normalized_number(*normalized):std::nullopt;
}

inline Value convert_number(const Value& value){
    if(value.is_number())return value;
    if(value.is_bool())return Value(value.as_bool()?1.0:0.0);
    if(value.is_string())return Value(parse_number_text(value.as_string()).value_or(0.0));
    return Value(0.0);
}

inline std::optional<std::int64_t> parse_integer_text(std::string_view text){
    std::string storage;
    const auto normalized=detail::normalize_numeric_text(text,storage);
    if(!normalized)return std::nullopt;
    // Retain exact signed 64-bit integer parsing before the double rounding
    // step, and reject out-of-range whole-integer strings deterministically.
    std::int64_t exact=0;
    const auto first=normalized->data(),last=first+normalized->size();
    const auto direct=std::from_chars(first,last,exact);
    if(direct.ptr==last){
        if(direct.ec==std::errc{})return exact;
        if(direct.ec==std::errc::result_out_of_range)return std::nullopt;
    }
    const auto parsed=detail::parse_normalized_number(*normalized);
    return parsed?truncate_i64(*parsed):std::nullopt;
}
} // namespace raven
