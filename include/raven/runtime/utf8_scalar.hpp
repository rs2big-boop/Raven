#pragma once
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
namespace raven::utf8 {
struct Scalar {std::uint32_t value=0;std::size_t width=0;};
inline bool valid_scalar(std::uint32_t cp) noexcept {
    return cp<=0x10ffff&&!(cp>=0xd800&&cp<=0xdfff);
}
// Strict UTF-8 scalar decoding. NUL, controls and Unicode noncharacters
// are valid scalar values; GUI single-line restrictions are separate.
inline Scalar decode(std::string_view text,std::size_t pos) noexcept {
    if(pos>=text.size())return {};
    const auto first=static_cast<unsigned char>(text[pos]);
    if(first<0x80)return {first,1};
    std::size_t n=0;std::uint32_t cp=0,min=0;
    if(first>=0xc2&&first<=0xdf){n=2;cp=first&31;min=0x80;}
    else if(first>=0xe0&&first<=0xef){n=3;cp=first&15;min=0x800;}
    else if(first>=0xf0&&first<=0xf4){n=4;cp=first&7;min=0x10000;}
    else return {};
    if(n>text.size()-pos)return {};
    for(std::size_t i=1;i<n;++i){
        const auto b=static_cast<unsigned char>(text[pos+i]);if((b&0xc0)!=0x80)return {};
        cp=(cp<<6)|(b&63);
    }
    if(cp<min||!valid_scalar(cp))return {};
    return {cp,n};
}
inline bool valid(std::string_view text) noexcept {
    for(std::size_t p=0;p<text.size();){auto s=decode(text,p);if(!s.width)return false;p+=s.width;}
    return true;
}
inline void append(std::string& out,std::uint32_t cp){
    if(!valid_scalar(cp))throw std::invalid_argument("Invalid Unicode scalar value.");
    const auto byte=[&](unsigned c){out.push_back(static_cast<char>(static_cast<unsigned char>(c)));};
    if(cp<0x80)byte(cp);
    else if(cp<0x800){byte(0xc0|(cp>>6));byte(0x80|(cp&63));}
    else if(cp<0x10000){byte(0xe0|(cp>>12));byte(0x80|((cp>>6)&63));byte(0x80|(cp&63));}
    else{byte(0xf0|(cp>>18));byte(0x80|((cp>>12)&63));byte(0x80|((cp>>6)&63));byte(0x80|(cp&63));}
}
inline std::size_t length(std::string_view text){
    std::size_t n=0;
    for(std::size_t p=0;p<text.size();++n){auto s=decode(text,p);if(!s.width)throw std::invalid_argument("Invalid UTF-8.");p+=s.width;}
    return n;
}
inline std::string reverse(std::string_view text){
    std::string out;out.reserve(text.size());
    for(std::size_t end=text.size();end>0;){
        std::size_t start=end-1;
        while(start>0&&(static_cast<unsigned char>(text[start])&0xc0)==0x80&&end-start<4)--start;
        const auto s=decode(text,start);
        if(!s.width||s.width!=end-start)throw std::invalid_argument("Invalid UTF-8.");
        out.append(text.substr(start,s.width));end=start;
    }
    return out;
}
}
