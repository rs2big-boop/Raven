#include "raven/runtime/binary_codec.hpp"

#include <array>
#include <cstdint>
#include <stdexcept>

namespace raven::encoding {
namespace {
constexpr std::string_view alphabet="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
constexpr char hex_digits[]="0123456789abcdef";
constexpr auto make_base64_table(){
    std::array<std::int8_t,256> result{};
    result.fill(-1);
    for(std::size_t i=0;i<alphabet.size();++i)
        result[static_cast<unsigned char>(alphabet[i])]=static_cast<std::int8_t>(i);
    return result;
}
constexpr auto base64_table=make_base64_table();
constexpr bool ascii_whitespace(unsigned char c) noexcept {
    return c==' '||c=='\t'||c=='\r'||c=='\n';
}
constexpr int hex_value(unsigned char c) noexcept {
    if(c>='0'&&c<='9')return c-'0';
    if(c>='a'&&c<='f')return c-'a'+10;
    if(c>='A'&&c<='F')return c-'A'+10;
    return -1;
}
[[noreturn]] void fail(const char* operation,const char* reason){
    throw std::runtime_error(std::string(operation)+"(): "+reason);
}
void check_length(std::size_t size,const char* operation){
    if(size>max_binary_bytes)fail(operation,"input or output exceeds 64 MiB");
}
} // namespace

std::string base64_encode(std::string_view bytes){
    check_length(bytes.size(),"base64_encode");
    const auto size=((bytes.size()+2)/3)*4;
    check_length(size,"base64_encode");
    std::string output(size,'=');
    const auto* input=reinterpret_cast<const unsigned char*>(bytes.data());
    std::size_t i=0,j=0;
    for(;bytes.size()-i>=3;i+=3,j+=4){
        const std::uint32_t block=(std::uint32_t(input[i])<<16)|
            (std::uint32_t(input[i+1])<<8)|input[i+2];
        output[j]=alphabet[(block>>18)&63];output[j+1]=alphabet[(block>>12)&63];
        output[j+2]=alphabet[(block>>6)&63];output[j+3]=alphabet[block&63];
    }
    if(i<bytes.size()){
        const std::uint32_t block=(std::uint32_t(input[i])<<16)|
            (i+1<bytes.size()?std::uint32_t(input[i+1])<<8:0);
        output[j]=alphabet[(block>>18)&63];output[j+1]=alphabet[(block>>12)&63];
        if(i+1<bytes.size())output[j+2]=alphabet[(block>>6)&63];
    }
    return output;
}

std::string base64_decode(std::string_view text){
    check_length(text.size(),"base64_decode");
    // Validate the complete input before allocation. ASCII whitespace is
    // accepted for wrapped data; the alphabet and final padding are strict.
    std::size_t symbols=0,padding=0;
    unsigned last=0;
    for(unsigned char c:text){
        if(ascii_whitespace(c))continue;
        if(c=='='){if(++padding>2)fail("base64_decode","invalid padding");continue;}
        const int value=base64_table[c];
        if(value<0||padding)fail("base64_decode","invalid alphabet or data after padding");
        ++symbols;last=static_cast<unsigned>(value);
    }
    const auto remainder=symbols%4;
    if(remainder==1)fail("base64_decode","incomplete final group");
    if(padding&&(remainder==0||padding!=4-remainder))
        fail("base64_decode","invalid padding");
    // A canonical final sextet contains zero unused bits; otherwise several
    // distinct strings would silently decode to the same byte sequence.
    if((remainder==2&&(last&15))||(remainder==3&&(last&3)))
        fail("base64_decode","nonzero unused tail bits");
    const auto size=(symbols/4)*3+(remainder?remainder-1:0);
    check_length(size,"base64_decode");
    std::string output(size,'\0');
    std::uint32_t accumulator=0;unsigned bits=0;std::size_t j=0;
    for(unsigned char c:text){
        const int value=base64_table[c];
        if(value<0)continue; // validation accounted for all whitespace and padding
        accumulator=(accumulator<<6)|static_cast<unsigned>(value);
        bits+=6;
        if(bits>=8){
            bits-=8;
            output[j++]=static_cast<char>((accumulator>>bits)&255);
        }
    }
    return output;
}

std::string hex_encode(std::string_view bytes){
    check_length(bytes.size(),"hex_encode");
    if(bytes.size()>max_binary_bytes/2)fail("hex_encode","output exceeds 64 MiB");
    std::string output(bytes.size()*2,'\0');
    std::size_t j=0;
    for(unsigned char c:bytes){
        output[j++]=hex_digits[c>>4];output[j++]=hex_digits[c&15];
    }
    return output;
}

std::string hex_decode(std::string_view text){
    check_length(text.size(),"hex_decode");
    if(text.size()%2)fail("hex_decode","expected an even number of hexadecimal digits");
    std::string output(text.size()/2,'\0');
    for(std::size_t i=0,j=0;i<text.size();i+=2,++j){
        const auto hi=hex_value(static_cast<unsigned char>(text[i]));
        const auto lo=hex_value(static_cast<unsigned char>(text[i+1]));
        if(hi<0||lo<0)fail("hex_decode","invalid hexadecimal digit");
        output[j]=static_cast<char>((hi<<4)|lo);
    }
    return output;
}
} // namespace raven::encoding
