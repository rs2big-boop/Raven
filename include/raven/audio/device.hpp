#pragma once
#include "raven/audio/mixer.hpp"
namespace raven::audio {
namespace detail {
// Stable SDL2 public SDL_AudioSpec ABI. No SDL headers needed in release.
struct SdlAudioSpec {int freq;std::uint16_t format;std::uint8_t channels,silence;std::uint16_t samples,padding;std::uint32_t size;void(*callback)(void*,std::uint8_t*,int);void* userdata;};
}
inline constexpr std::size_t max_mixers=4,device_queue_frames=2048;
bool device_available(); // library API only, not physical-device availability
Handle open(bool native);
bool is_native(Handle);
void close(Handle);
Handle add_clip(Handle,Clip);
void remove_clip(Handle,Handle clip);
Handle play(Handle,Handle clip,int gain,int pan,bool loop);
bool stop(Handle,Handle voice);
bool playing(Handle,Handle voice);
std::vector<std::int16_t> render(Handle,std::size_t frames); // headless only
// Refill at most the bounded queue target. No queue fill when voices idle.
std::size_t pump(Handle);
struct DeviceStats {MixerStats mixer;bool native,running;std::size_t queued_frames;};
DeviceStats stats(Handle);
}
