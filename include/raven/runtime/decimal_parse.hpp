#pragma once

#include <cerrno>
#include <charconv>
#include <cmath>
#include <limits>
#include <locale>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>

#if defined(_WIN32) || defined(__APPLE__) || defined(__linux__)
#include <locale.h>
#include <stdlib.h>
#endif
#if defined(__APPLE__) && __has_include(<xlocale.h>)
#include <xlocale.h>
#endif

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

// C floating conversion also recognizes whitespace, hexadecimal numbers
// and non-finite words. Keep only the decimal grammar recognized by Raven.
inline bool valid_decimal_text(std::string_view text){
    std::size_t i=0;
    const auto digit=[](char c){return c>='0'&&c<='9';};
    if(i<text.size()&&(text[i]=='-'||text[i]=='+'))++i;
    bool digits=false;
    while(i<text.size()&&digit(text[i])){digits=true;++i;}
    if(i<text.size()&&text[i]=='.'){
        ++i;
        while(i<text.size()&&digit(text[i])){digits=true;++i;}
    }
    if(!digits)return false;
    if(i<text.size()&&(text[i]=='e'||text[i]=='E')){
        ++i;
        if(i<text.size()&&(text[i]=='-'||text[i]=='+'))++i;
        const auto first=i;
        while(i<text.size()&&digit(text[i]))++i;
        if(i==first)return false;
    }
    return i==text.size();
}

// libc++'s num_get may report underflow through failbit even when the
// rounded double is finite (a subnormal or signed zero). Use an explicit
// classic C locale, independent of the process locale, on supported hosts.
inline std::optional<double> parse_decimal_fallback(std::string_view text){
    if(!valid_decimal_text(text))return std::nullopt;
#if defined(_WIN32) || defined(__APPLE__) || defined(__linux__)
    struct RestoreErrno{int previous=errno;~RestoreErrno(){errno=previous;}};
    const RestoreErrno restore_errno;
    struct NumericLocale {
#if defined(_WIN32)
        _locale_t value=::_create_locale(LC_NUMERIC,"C");
        ~NumericLocale(){if(value)::_free_locale(value);}
#else
        locale_t value=::newlocale(LC_NUMERIC_MASK,"C",locale_t{});
        ~NumericLocale(){if(value)::freelocale(value);}
#endif
    };
    static const NumericLocale classic{};
    if(!classic.value)return std::nullopt;

    const std::string terminated(text);
    char* end=nullptr;
    errno=0;
#if defined(_WIN32)
    const double value=::_strtod_l(terminated.c_str(),&end,classic.value);
#else
    const double value=::strtod_l(terminated.c_str(),&end,classic.value);
#endif
    // ERANGE may indicate finite underflow, or overflow saturated at the
    // largest finite magnitude under a directed FP rounding mode. Reject
    // overflow but preserve correctly rounded subnormals and signed zero.
    if(end!=terminated.c_str()+terminated.size()||!std::isfinite(value)||
       (errno==ERANGE&&std::abs(value)>=std::numeric_limits<double>::max()))
        return std::nullopt;
    return value;
#else
    // Retain the standard-library path on other toolchains.
    double value=0;
    std::istringstream converted{std::string(text)};
    converted.imbue(std::locale::classic());
    converted>>std::noskipws>>value;
    if(converted.fail()||!converted.eof()||!std::isfinite(value))return std::nullopt;
    return value;
#endif
}
} // namespace detail

// Range errors from charconv are retried with a locale-independent
// conversion that preserves finite subnormals and signed underflow.
inline std::optional<double> parse_finite_decimal(std::string_view text){
    if(text.empty())return std::nullopt;
    double value=0;
    if(detail::parse_decimal_fast(text,value))return value;
    return detail::parse_decimal_fallback(text);
}
} // namespace raven
