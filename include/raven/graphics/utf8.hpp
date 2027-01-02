#pragma once
#include <cstddef>
#include <string_view>

namespace raven::graphics::detail {
// Strict, single-line UTF-8; no overlong forms, surrogates or control bytes.
inline std::size_t utf8_width(std::string_view s,std::size_t pos) {
    if(pos>=s.size())return 0;
    const auto first=static_cast<unsigned char>(s[pos]);
    unsigned cp=first,min=0;std::size_t n=1;
    if(first>=0xc2&&first<=0xdf){n=2;cp=first&31;min=0x80;}
    else if(first>=0xe0&&first<=0xef){n=3;cp=first&15;min=0x800;}
    else if(first>=0xf0&&first<=0xf4){n=4;cp=first&7;min=0x10000;}
    else if(first>=0x80)return 0;
    if(n>s.size()-pos)return 0;
    for(std::size_t i=1;i<n;++i){
        const auto c=static_cast<unsigned char>(s[pos+i]);
        if((c&0xc0)!=0x80)return 0;
        cp=(cp<<6)|(c&63);
    }
    if(cp<min||cp>0x10ffff||(cp>=0xd800&&cp<=0xdfff)||
       cp<32||(cp>=127&&cp<=159)||cp==0x2028||cp==0x2029)return 0;
    return n;
}
inline bool single_line_utf8(std::string_view s) {
    for(std::size_t p=0;p<s.size();){const auto n=utf8_width(s,p);if(!n)return false;p+=n;}
    return true;
}
// Explicit LF or CRLF lines, with empty/trailing lines preserved.
// No copied substrings or dynamic line storage.
template<class Visit> void paragraph_lines(std::string_view text,Visit visit){
    for(;;){
        const auto end=text.find('\n');
        auto line=text.substr(0,end);
        if(end!=std::string_view::npos&&!line.empty()&&line.back()=='\r')line.remove_suffix(1);
        visit(line);
        if(end==std::string_view::npos)break;
        text.remove_prefix(end+1);
    }
}
inline bool paragraph_utf8(std::string_view text){
    if(text.size()>256)return false;
    bool valid=true;std::size_t count=0;
    paragraph_lines(text,[&](std::string_view line){if(++count>64||!single_line_utf8(line))valid=false;});
    return valid;
}
inline std::size_t previous_utf8(std::string_view s,std::size_t p) {
    if(p)do{--p;}while(p&&(static_cast<unsigned char>(s[p])&0xc0)==0x80);
    return p;
}
}
