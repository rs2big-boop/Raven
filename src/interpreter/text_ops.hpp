#pragma once
#include <cctype>
#include <string>
#include <string_view>
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <vector>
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

// Preserve the legacy space-delimited byte semantics of str_title without
// allocating one temporary string/array item per word.
inline std::string title_space_bytes(std::string s){
    bool first=true;std::size_t written=0;
    for(char c:s){
        if(c==' '){first=true;continue;}
        if(first){
            if(written)s[written++]=' ';
            c=static_cast<char>(std::toupper(static_cast<unsigned char>(c)));first=false;
        }
        s[written++]=c;
    }
    if(!written)return {};
    // Avoid retaining a very large input allocation for a much smaller result.
    if(s.capacity()>4096&&written<s.capacity()/2)return std::string(s.data(),written);
    s.resize(written);return s;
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

inline constexpr std::size_t max_generated_text_bytes=64u*1024u*1024u;
inline std::string repeat_text(std::string_view src,std::size_t count){
    if(src.empty()||!count)return {};
    if(count>max_generated_text_bytes/src.size())throw std::length_error("Repeated text exceeds 64 MiB.");
    const auto total=src.size()*count;
    std::string result(total,'\0');
    std::memcpy(result.data(),src.data(),src.size());
    for(std::size_t filled=src.size();filled<total;){
        const auto n=std::min(filled,total-filled);
        std::memcpy(result.data()+filled,result.data(),n);filled+=n;
    }
    return result;
}
inline std::string pad_text(std::string text,std::size_t width,char fill,bool left){
    if(width<=text.size())return text;
    if(width>max_generated_text_bytes)throw std::length_error("Padded text exceeds 64 MiB.");
    const auto extra=width-text.size();
    if(left)text.insert(0,extra,fill);else text.append(extra,fill);
    return text;
}

inline std::size_t count_text(std::string_view source,std::string_view needle,bool overlap){
    if(needle.empty())return 0;
    if(needle.size()==1)return static_cast<std::size_t>(std::count(source.begin(),source.end(),needle.front()));
    std::size_t count=0,pos=0;
    while((pos=source.find(needle,pos))!=std::string_view::npos){++count;pos+=overlap?1:needle.size();}
    return count;
}
inline bool ascii_word_space(unsigned char c) noexcept {
    return c==' '||c=='\t'||c=='\n'||c=='\r'||c=='\v'||c=='\f';
}
inline constexpr std::size_t max_text_parts=1000000;
inline std::vector<std::string> split_ascii_words(std::string_view src){
    if(src.size()>max_generated_text_bytes)throw std::length_error("Text input exceeds 64 MiB.");
    std::vector<std::string> out;
    for(std::size_t i=0;i<src.size();){
        while(i<src.size()&&ascii_word_space(static_cast<unsigned char>(src[i])))++i;
        const auto start=i;while(i<src.size()&&!ascii_word_space(static_cast<unsigned char>(src[i])))++i;
        if(start!=i){if(out.size()>=max_text_parts)throw std::length_error("Text parts exceed one million.");out.emplace_back(src.substr(start,i-start));}
    }
    return out;
}
inline std::vector<std::string> split_universal_lines(std::string_view src){
    if(src.size()>max_generated_text_bytes)throw std::length_error("Text input exceeds 64 MiB.");
    std::vector<std::string> out;std::size_t start=0;
    const auto append=[&](std::size_t end){
        if(out.size()>=max_text_parts)throw std::length_error("Text parts exceed one million.");
        out.emplace_back(src.substr(start,end-start));
    };
    for(std::size_t i=0;i<src.size();++i){
        if(src[i]!='\r'&&src[i]!='\n')continue;
        append(i);
        if(src[i]=='\r'&&i+1<src.size()&&src[i+1]=='\n')++i;
        start=i+1;
    }
    append(src.size());return out;
}
inline std::string pattern_pad(std::string text,std::size_t width,std::string_view pattern,bool left){
    if(width<=text.size())return text;
    if(pattern.empty())pattern=" ";
    if(width>max_generated_text_bytes)throw std::length_error("Padded text exceeds 64 MiB.");
    const auto remaining=width-text.size();
    const auto blocks=remaining/pattern.size()+(remaining%pattern.size()!=0);
    if(blocks>(max_generated_text_bytes-text.size())/pattern.size())throw std::length_error("Padded text exceeds 64 MiB.");
    auto fill=repeat_text(pattern,blocks);
    if(left){fill+=text;return fill;}
    text+=fill;return text;
}
}
