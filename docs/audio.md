# Audio: low-overhead game sound effects

Raven's audio mixer accepts application-provided mono or stereo 16-bit PCM
samples and uncompressed PCM WAV files (8–192 kHz). It outputs interleaved
stereo at 48 kHz, with deterministic linear interpolation, independent voices,
volume, stereo pan, looping and saturated mixing. The C++ mix operation does
not allocate; clips are shared by all their active voices.

- `audio_open(false)` creates a headless mixer, while `audio_open(true)`
  explicitly opens an SDL2 playback device. `audio_available()` checks only
  the optional SDL2 API; device open may still fail.
- `audio_load_wav(mixer,path)`, `audio_pcm(mixer,rate,channels,samples)`
  return a clip handle. PCM values must be integers -32768..32767.
- `audio_play(mixer,clip,volume,pan,loop)` returns a voice. Volume is
  0..1000, pan -1000..1000 (0 is center). `audio_stop` and
  `audio_playing` address a voice. `audio_unload(mixer,clip)` stops the
  clip's voices and releases its storage.
- `audio_render(mixer,frames)` produces a deterministic PCM array for headless
  mixers only, up to 4096 frames per call. `audio_pump(mixer)` fills a native
  device queue up to 2048 frames; call it regularly in the game loop (roughly
  every 10–20 ms). It never enqueues more samples when voices are idle.
  Stopping a voice does not retract its already queued samples; the bounded
  queue represents up to ~43 ms of application-side audio, excluding device
  buffering. `audio_playing` refers to the mixer timeline, not the speakers.
- `audio_stats(mixer)` reports clips, voices, clip_bytes, frames_mixed,
  queued_frames, native, and running. `audio_close(mixer)` frees all resources.

The implementation limits the process to four mixers, each with 128 clips,
16 MiB clip storage, and 64 voices. Script PCM uploads are capped at 131072
samples per call. WAV chunks, lengths and channel alignment are validated.
A device is optional, and native operations are subject to the existing FFI
policy. No recording or microphone access is provided. The initial API is
for short sound effects, not streaming compressed media, spatial/HRTF audio
or a professional music playback system.
