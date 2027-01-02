#include "raven/runtime/gzip_codec.hpp"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <stdexcept>
#ifdef RAVEN_GZIP_HEADERS
#include <zlib.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#endif
namespace raven::gzip {
#ifdef RAVEN_GZIP_HEADERS
namespace {
class Codec {
#ifdef _WIN32
    HMODULE library=nullptr;
#else
    void* library=nullptr;
#endif
    template<class F> F symbol(const char* name) const {
#ifdef _WIN32
        return reinterpret_cast<F>(GetProcAddress(library,name));
#else
        return reinterpret_cast<F>(dlsym(library,name));
#endif
    }
public:
    decltype(&::zlibVersion) version=nullptr;
    decltype(&::deflateInit2_) init_deflate=nullptr;
    decltype(&::deflate) deflate_call=nullptr;
    decltype(&::deflateEnd) end_deflate=nullptr;
    decltype(&::inflateInit2_) init_inflate=nullptr;
    decltype(&::inflate) inflate_call=nullptr;
    decltype(&::inflateEnd) end_inflate=nullptr;
    Codec(){
        const auto* override_path=std::getenv("RAVEN_ZLIB_LIBRARY");
#ifdef _WIN32
        const char* names[]={"zlib1.dll","zlib.dll"};
        const auto open=[](const char* name){return LoadLibraryA(name);};
#elif defined(__APPLE__)
        const char* names[]={"/usr/lib/libz.1.dylib","libz.1.dylib","libz.dylib"};
        const auto open=[](const char* name){return dlopen(name,RTLD_NOW|RTLD_LOCAL);};
#else
        const char* names[]={"libz.so.1","libz.so"};
        const auto open=[](const char* name){return dlopen(name,RTLD_NOW|RTLD_LOCAL);};
#endif
        if(override_path&&*override_path)library=open(override_path);
        else for(const auto* name:names)if((library=open(name)))break;
        if(!library)return;
        version=symbol<decltype(version)>("zlibVersion");
        init_deflate=symbol<decltype(init_deflate)>("deflateInit2_");
        deflate_call=symbol<decltype(deflate_call)>("deflate");
        end_deflate=symbol<decltype(end_deflate)>("deflateEnd");
        init_inflate=symbol<decltype(init_inflate)>("inflateInit2_");
        inflate_call=symbol<decltype(inflate_call)>("inflate");
        end_inflate=symbol<decltype(end_inflate)>("inflateEnd");
    }
    ~Codec(){
        if(!library)return;
#ifdef _WIN32
        FreeLibrary(library);
#else
        dlclose(library);
#endif
    }
    Codec(const Codec&)=delete;Codec& operator=(const Codec&)=delete;
    explicit operator bool() const noexcept{const char* v=version?version():nullptr;return v&&v[0]==ZLIB_VERSION[0]&&init_deflate&&deflate_call&&end_deflate&&init_inflate&&inflate_call&&end_inflate;}
};
[[noreturn]] void unavailable(){throw std::runtime_error("Optional gzip codec requires zlib headers at build time and a compatible runtime library.");}
void validate_input(std::string_view input){if(input.size()>max_bytes)throw std::runtime_error("Gzip input exceeds 64 MiB.");}
template<class End>
struct StreamGuard {z_stream& stream;End end;~StreamGuard(){end(&stream);}};
}
bool available(){return static_cast<bool>(Codec{});}
std::string compress(std::string_view input,int level){
    validate_input(input);
    if(level< -1||level>9)throw std::runtime_error("Gzip level must be -1..9.");
    Codec codec;if(!codec)unavailable();
    z_stream stream{};stream.next_in=reinterpret_cast<Bytef*>(const_cast<char*>(input.data()));stream.avail_in=static_cast<uInt>(input.size());
    if(codec.init_deflate(&stream,level,Z_DEFLATED,MAX_WBITS+16,8,Z_DEFAULT_STRATEGY,ZLIB_VERSION,sizeof(stream))!=Z_OK)
        throw std::runtime_error("Could not initialize gzip compression.");
    StreamGuard guard{stream,codec.end_deflate};
    std::array<unsigned char,65536> chunk{};std::string output;
    for(;;){
        stream.next_out=chunk.data();stream.avail_out=static_cast<uInt>(chunk.size());
        const auto before=stream.avail_in;const int status=codec.deflate_call(&stream,Z_FINISH);
        const auto n=chunk.size()-stream.avail_out;
        if(n>max_bytes-output.size())throw std::runtime_error("Gzip output exceeds 64 MiB.");
        if(n)output.append(reinterpret_cast<const char*>(chunk.data()),n);
        if(status==Z_STREAM_END){if(stream.avail_in)throw std::runtime_error("Invalid gzip compressor state.");return output;}
        if(status!=Z_OK||(!n&&before==stream.avail_in))throw std::runtime_error("Gzip compression failed.");
    }
}
std::string decompress(std::string_view input,std::size_t limit){
    validate_input(input);if(limit>max_bytes)throw std::runtime_error("Gzip output limit exceeds 64 MiB.");
    Codec codec;if(!codec)unavailable();
    z_stream stream{};stream.next_in=reinterpret_cast<Bytef*>(const_cast<char*>(input.data()));stream.avail_in=static_cast<uInt>(input.size());
    if(codec.init_inflate(&stream,MAX_WBITS+16,ZLIB_VERSION,sizeof(stream))!=Z_OK)
        throw std::runtime_error("Could not initialize gzip decompression.");
    StreamGuard guard{stream,codec.end_inflate};
    std::array<unsigned char,65536> chunk{};std::string output;
    for(;;){
        const auto capacity=std::min(chunk.size(),limit-output.size()+1);
        stream.next_out=chunk.data();stream.avail_out=static_cast<uInt>(capacity);
        const auto before=stream.avail_in;const int status=codec.inflate_call(&stream,Z_NO_FLUSH);
        const auto n=capacity-stream.avail_out;
        if(n>limit-output.size())throw std::runtime_error("Gzip output exceeds requested limit.");
        if(n)output.append(reinterpret_cast<const char*>(chunk.data()),n);
        if(status==Z_STREAM_END){
            if(stream.avail_in)throw std::runtime_error("Gzip input must contain exactly one member.");
            return output;
        }
        if(status!=Z_OK||(!n&&before==stream.avail_in))throw std::runtime_error("Invalid or incomplete gzip stream.");
    }
}
#else
bool available(){return false;}
std::string compress(std::string_view,int){throw std::runtime_error("Optional gzip codec is unavailable.");}
std::string decompress(std::string_view,std::size_t){throw std::runtime_error("Optional gzip codec is unavailable.");}
#endif
}
