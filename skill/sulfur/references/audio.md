# Audio, Spatial Rendering, Node Graphs, Acoustics, PipeWire, and WASAPI

Sulfur Audio is an independent, platform-neutral subsystem depending only on `//:sulfur_status` and `//:sulfur_math_core` (zero Vulkan, Graphics, Window, UI, Input, or PipeWire build dependency in the base target). Prefer high-level loaders (`sulfur_audio_load`), `sulfur_audio_sound`, `sulfur_audio_renderer` / `sulfur_scene_audio`, and `sulfur_audio_graph` before managing raw streams or sample buffers manually.

## Targets, Packages, and Headers

| Capability | Bazel Target | SDK Package | Public Headers |
| --- | --- | --- | --- |
| Core Audio, Sounds, Mixer, Spatial Renderer, Graphs, Ambisonics, HRTF/Binaural, Acoustics, Reverb, Physical Synth, Post-Processing | `//:sulfur_audio` | `sulfur-audio` | `<sulfur/audio.h>`, `<sulfur/audio/{graph,ambisonics,hrtf,binaural,acoustics,reverb,physical,post}.h>` |
| Linux PipeWire Audio Backend (`libpipewire-0.3.so.0`) | `//:sulfur_audio_pipewire` | `sulfur-audio-pipewire` | `<sulfur/audio/pipewire.h>` |
| Automatic Audio File Loading (WAV, MIDI, Vorbis, Opus, FLAC, MP3, AAC/MP4, IAMF) | `//:sulfur_format_audio` (or individual `//:sulfur_format_audio_*`) | `sulfur-format-audio` (`sulfur-format-opus`) | `<sulfur/format/audio.h>`, `<sulfur/format/audio/{codec,opus,iamf,midi,wav,flac,vorbis,mp3,aac,webm}.h>` |
| Scene-to-Audio Spatial & Acoustic Bridge | `//:sulfur_scene_audio` | `sulfur-scene-audio` | `<sulfur/scene_audio.h>`, `<sulfur/scene_acoustics.h>` |
| Opus over WebTransport | `//:sulfur_audio_opus_webtransport` | `sulfur-network-webtransport-audio` | `<sulfur/format/audio/opus_webtransport.h>` |

## 1. High-Level API: Loading, Sounds, Playback, and Scene Audio

### Load Encoded Audio (`<sulfur/format/audio.h>`)
```c
sulfur_audio_decoder *dec = NULL;
sulfur_audio_resource *res = NULL;
sulfur_audio_sound *sound = NULL;

sulfur_audio_load(location, &dec); /* File, URL, data:, or provider URI; auto-detects codec */
sulfur_audio_decoder_create_resource(dec, NULL, &res); /* Decodes into immutable shared PCM */
sulfur_audio_decoder_destroy(dec);

sulfur_audio_sound_create(res, &sound);
sulfur_audio_sound_set_gain(sound, 0.8f);
sulfur_audio_sound_start(sound, 0);
```
- Use `sulfur_audio_load_memory` for in-memory bytes (makes its own copy), or `sulfur_audio_decoder_read` / `sulfur_audio_decoder_feed` to stream large files into a `sulfur_audio_source_create_stream` without full decoding.
- Supported formats: WAV, MIDI (synthesize via `sulfur_audio_synth`), Ogg Vorbis, Ogg/packet Opus, FLAC, MP3, AAC/MP4, and IAMF (`<sulfur/format/audio/iamf.h>`).

### Resources, Sources, and Sounds (`<sulfur/audio.h>`)
- **`sulfur_audio_resource`**: Immutable reference-counted PCM (`create`, `retain`, `destroy`, `get_view`) shareable across many concurrent sounds.
- **`sulfur_audio_source`**: Stateful reader over a resource (`create_resource`), callback (`create_generator`), or lock-free ring buffer (`create_stream`, `stream_{writable,write,end,clear,starved}`). Supports `set_looping`, `set_loop_region`, `seek`, `read`.
- **`sulfur_audio_sound`**: Playback instance (`create`, `create_generator`, `create_stream`) with sample-accurate timeline scheduling (`start`, `stop`, `pause`, `resume`, `seek`), `set_sample_rate`, `set_pitch` (up to `SULFUR_AUDIO_MAX_PITCH = 4.0f`), `set_playback_rate`, `set_gain`, `set_spatial` (`ELLIPSOID`/`LINEAR`/`INVERSE`/`EXPONENTIAL`/`NONE` distance models + directional cones), smooth parameter ramps (`ramp`, `ramp_spatial`), status/event polling (`get_status`, `poll_event`), and direct `render`/`mix`.

### Device Output & PipeWire (`<sulfur/audio.h>`, `<sulfur/audio/pipewire.h>`)
- Create an isolated context (`sulfur_audio_context_create(&ctx)`) — no global singleton.
- On Linux, `sulfur_audio_playback_create` / `sulfur_audio_capture_create` with `SULFUR_AUDIO_DEFAULT_DEVICE` auto-initialize the PipeWire backend when `//:sulfur_audio_pipewire` (or `libsulfur-audio-pipewire`) is available.
- On Windows, the same calls auto-initialize the WASAPI backend in `//:sulfur_audio`. PipeWire remains Linux-only.
- For deterministic headless/offline tests or recording, initialize `sulfur_audio_backend_initialize(ctx, sulfur_audio_offline_backend())` and pump via `sulfur_audio_offline_{render,capture}` (or render directly from a mixer/renderer/graph without opening a stream).
- **Hot-Plug & Reconnect**: `sulfur_audio_device_poll_event` automatically refreshes snapshots on PipeWire registry changes (`ADDED`, `REMOVED`, `DEFAULT_CHANGED`). Named-device streams report `DISCONNECTED` on unplug; move/reopen via `sulfur_audio_stream_reconnect`.
- **Driving Output**: Wrap a playback stream with `sulfur_audio_destination_create_stream(stream, block_frames, &dest)` and service it via `sulfur_audio_renderer_service_stream` or `sulfur_audio_mixer_service_stream` from a producer thread or timer.

### Scene Audio & Acoustics (`<sulfur/scene_audio.h>`, `<sulfur/scene_acoustics.h>`)
- `sulfur_scene_audio_create(scene_instance, renderer, capacity, &bridge)` attaches `sulfur_audio_element *`s to Scene occurrences (`sulfur_scene_audio_attach`, `set_emitter`, `detach`).
- Each frame: derive listener from a Scene camera pose (`sulfur_scene_audio_listener`) or occurrence (`sulfur_scene_audio_occurrence_listener`) and call `sulfur_scene_audio_update(bridge, &listener)`.
- Add geometry-driven occlusion, 6-band transmission, early reflections, and reverb zones via `sulfur_scene_acoustic_geometry_create` + `sulfur_scene_audio_set_acoustics`, `sulfur_scene_audio_set_reflections`, and `sulfur_scene_acoustic_zones_create` + `sulfur_scene_audio_set_zones`.

## 2. Real-Time Lock-Free Graphs, Spatial Rendering, and Synthesis

### Lock-Free Processing Graphs (`<sulfur/audio/graph.h>`)
Web Audio / X3D-compatible DAG with all buffers preallocated up front (`SULFUR_AUDIO_GRAPH_BLOCK_FRAMES = 128` default):
- Create with `sulfur_audio_graph_create(&desc, &graph)`; get sink via `sulfur_audio_graph_get_output`.
- Nodes: `create_sound` (borrows `sulfur_audio_sound`), `create_constant`, `create_gain`, `create_delay`, `create_oscillator` (with optional `sulfur_audio_periodic_wave`), `create_biquad` (8 filter types + `biquad_response`), `create_compressor`, `create_convolver` (FFT impulse convolution), `create_waveshaper`, `create_analyser` (32..32768 FFT time/frequency readouts), `create_splitter`, `create_merger`, `create_selector`.
- Wiring: `sulfur_audio_node_{connect,disconnect}`, audio-rate modulation `connect_param` / `disconnect_param` (cycles without a delay node are rejected).
- Automation (`AudioParam`): `set_param`, `set_param_at`, `ramp_param` (`LINEAR`/`EXPONENTIAL`), `approach_param`, `cancel_param` (up to `SULFUR_AUDIO_PARAM_EVENT_CAPACITY = 16` queued events per param).
- Render via `sulfur_audio_graph_render` (or wrap as a `sulfur_audio_sound` via `sulfur_audio_graph_generate`). Control mutations queue lock-free; call `sulfur_audio_graph_collect(graph, &pending)` to reclaim destroyed nodes before freeing borrowed sounds.

### Channel, Object, Ambisonics, and Binaural Rendering
- **Output Layouts**: Standard speaker layouts (`MONO`, `STEREO`, `3_1_2`, `5_1`, `5_1_2`, `5_1_4`, `7_1`, `7_1_2`, `7_1_4`, `9_1_6`, `7_1_5_4`, `22_2`) via `sulfur_audio_layout_get_standard` or custom speaker angles (`<sulfur/audio.h>`).
- **Elements & Renderer**: Wrap sounds as `channel_based`, `spatial_channels`, `object_based` (azimuth/elevation/distance or `position_provider`), or `scene_based` (`<sulfur/audio/ambisonics.h>`, orders `0..7`, `SN3D`/`N3D`, quaternion field rotation). Mix them into `sulfur_audio_renderer` (with optional `gain_bus` groups, Doppler `enable_motion`, multi-band `set_element_bands`, early reflections `set_element_reflection`, room `set_reverb`, and `set_post_processing`).
- **Renderer Gain**: Use `sulfur_audio_renderer_get_output_gain` and `sulfur_audio_renderer_get_gain_bus_gain` to read the configured linear gains. Both start at unity and reflect successful setters immediately. Pass a live bus owned by the renderer. Serialize these queries with other control calls.
- **Binaural / HRTF (`<sulfur/audio/hrtf.h>`, `<sulfur/audio/binaural.h>`)**: Create analytic (`sulfur_audio_hrtf_create_spherical_head`) or measured HRIR (`sulfur_audio_hrtf_create`) sets and render headphones with `sulfur_audio_renderer_create_binaural` + `set_head_orientation`.
- **Acoustics, Reverb, Post, Physical & MIDI Synthesis**:
  - `<sulfur/audio/acoustics.h>`: 6-band materials/presets (`CONCRETE`..`CEILING_TILE`), refraction, diffraction, Sabine/Eyring RT60.
  - `<sulfur/audio/reverb.h>`: Standalone or renderer-integrated FDN reverb (`sulfur_audio_reverb_description_from_room`).
  - `<sulfur/audio/post.h>`: ITU-R BS.1770 loudness meter (`momentary`/`short_term`/`integrated` LUFS, true peak dBTP) and lookahead true-peak limiter.
  - `<sulfur/audio/physical.h>`: Modal impact/scrape synthesis (`sulfur_audio_physical_synth_{strike,scrape,render,generate}`) driven by `sulfur_vibration_mode`s from `<sulfur/math/physics.h>` (see [math-compute.md](math-compute.md)).
  - `<sulfur/audio.h>`: Polyphonic MIDI synthesizer (`sulfur_audio_synth_{create,send,render,generate}`).

## 3. Low-Level Escape Hatches & Vulkan Acceleration

- **Raw Streams, Buffers & Resampling**: `sulfur_audio_buffer_create`, `sulfur_audio_buffer_view_{slice,silence,downmix_mono,convert}`, `sulfur_audio_resampler_*`, direct `sulfur_audio_stream_{write,write_at,read,writable,readable}`.
- **Vulkan / Math Acceleration**: Pass `sulfur_math_context_executor(math_ctx)` (see [math-compute.md](math-compute.md)) to `sulfur_audio_mixer_set_acceleration`, `sulfur_audio_graph_render_accelerated`, `sulfur_audio_renderer_render_accelerated`, or `sulfur_scene_acoustic_geometry_trace_energy_accelerated` on a producer thread or offline render (never inside a real-time device callback).
- **Stream Clocks & A/V Sync**: `sulfur_audio_stream_get_clock(stream, &clock)` (non-blocking) + `sulfur_audio_clock_{frame_at,time_at}` align audio frames with `CLOCK_MONOTONIC` nanoseconds. Pass a fresh snapshot to `sulfur_audio_video_sync` (or `sulfur_video_playback_update` in [video.md](video.md)) to decide `HOLD`, `PRESENT`, or `DROP` for video frames.
- **Encoding & Remote Opus**: `sulfur_audio_encoder_{create,write,record,finish}` writes WAV/FLAC/Ogg Opus; `<sulfur/format/audio/opus.h>` provides 48 kHz datagram `sender`/`receiver` with FEC, PLC, and jitter buffering (plus WebTransport negotiation in `<sulfur/format/audio/opus_webtransport.h>`).

## 4. Resource Lifetime & Thread-Safety Rules

- **Real-Time Separation**: Control operations (create/destroy/refresh/start/stop/reconnect) run on application threads and may block. Real-time processing never allocates, locks, waits on Vulkan, or performs I/O; streams use lock-free SPSC ring buffers (one producer thread writes while the device thread reads) and graphs use bounded lock-free command queues.
- **Serialization**: Serialize control calls per `sulfur_audio_context`, `sulfur_audio_renderer`, `sulfur_audio_mixer`, `sulfur_audio_graph`, and `sulfur_scene_audio`. Independent contexts can run concurrently on separate threads.
- **Strict Destruction Order**:
  1. Remove elements from renderers/mixers/scene bridges; destroy `sulfur_scene_audio` -> `sulfur_scene_acoustic_{geometry,zones}`.
  2. Destroy `sulfur_audio_destination` -> `sulfur_audio_renderer` / `sulfur_audio_mixer` / `sulfur_audio_graph` (wait until `sulfur_audio_graph_collect` reports `pending_nodes == 0` before freeing borrowed sounds).
  3. Destroy `sulfur_audio_element` -> `sulfur_audio_sound` -> `sulfur_audio_source` -> `sulfur_audio_resource` / `sulfur_audio_hrtf`.
  4. Destroy `sulfur_audio_stream` -> `sulfur_audio_backend_shutdown` -> `sulfur_audio_context_destroy`. Keep any borrowed `sulfur_math_context` alive until acceleration is cleared (`NULL`) or renderers/mixers are destroyed.
