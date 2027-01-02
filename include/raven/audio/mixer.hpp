#pragma once

#include <array>
#include <cstdint>
#include <cstddef>
#include <span>
#include <vector>
#include <string>
#include <unordered_map>

namespace raven::audio {
using Handle = std::uint32_t;
inline constexpr std::uint32_t mixer_rate=48000;
inline constexpr std::size_t max_clip_bytes=16u*1024u*1024u;
inline constexpr std::size_t max_clips=128,max_voices=64,max_mix_frames=4096;
struct Clip {
    std::uint32_t rate=0;
    std::uint16_t channels=0;
    std::vector<std::int16_t> pcm;
    std::size_t frames()const noexcept{return channels?pcm.size()/channels:0;}
};
// PCM WAV: mono/stereo, 16-bit signed little-endian, 8–192 kHz.
Clip decode_wav(std::span<const std::uint8_t>);
Clip load_wav(const std::string& path);
struct MixerStats {std::size_t clips,voices,clip_bytes; std::uint64_t frames_mixed;};
// No device, callback, allocations or locks inside mix(). The owner may
// feed its output into an audio device or use it in a deterministic test.
class Mixer {
public:
    Mixer()=default;
    Mixer(const Mixer&)=delete;Mixer& operator=(const Mixer&)=delete;
    Mixer(Mixer&&)=delete;Mixer& operator=(Mixer&&)=delete;
public:
    Handle add(Clip);
    void remove(Handle clip);
    Handle play(Handle clip,int gain=1000,int pan=0,bool loop=false);
    bool stop(Handle voice) noexcept;
    bool playing(Handle voice)const noexcept;
    void mix(std::span<std::int16_t> stereo);
    MixerStats stats()const noexcept;
private:
    struct Voice {
        Handle id=0,clip=0;
        const Clip* data=nullptr; // node-based map keeps references stable
        std::uint64_t phase=0;
        std::int32_t left=0,right=0;
        bool loop=false;
    };
    std::unordered_map<Handle,Clip> clips_;
    std::array<Voice,max_voices> voices_{};
    std::size_t clip_bytes_=0;
    Handle next_clip_=1,next_voice_=1;
    std::uint64_t frames_mixed_=0;
};
}
