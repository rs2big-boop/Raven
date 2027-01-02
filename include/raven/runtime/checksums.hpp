#pragma once
#include <array>
#include <cstdint>
#include <string_view>

namespace raven::checksums {
inline constexpr auto crc32_table=[] {
    std::array<std::uint32_t,256> table{};
    for(std::uint32_t i=0;i<256;++i){
        std::uint32_t v=i;
        for(int bit=0;bit<8;++bit)v=(v>>1)^((v&1u)?0xedb88320u:0u);
        table[i]=v;
    }
    return table;
}();
// IEEE reflected CRC32, initial/final XOR all ones. Noncryptographic checksum.
inline std::uint32_t crc32(std::string_view data) noexcept {
    std::uint32_t crc=0xffffffffu;
    for(unsigned char b:data)crc=(crc>>8)^crc32_table[(crc^b)&0xffu];
    return crc^0xffffffffu;
}
// Adler-32. Reduce every 5552 bytes to keep both sums within uint32_t.
inline std::uint32_t adler32(std::string_view data) noexcept {
    constexpr std::uint32_t mod=65521u;
    std::uint32_t a=1,b=0,block=0;
    for(unsigned char value:data){
        a+=value;b+=a;
        if(++block==5552){a%=mod;b%=mod;block=0;}
    }
    a%=mod;b%=mod;return (b<<16)|a;
}
}
