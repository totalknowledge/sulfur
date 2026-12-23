# Video Playback, Recording, Vulkan Video, and A/V Sync

Sulfur Video provides a modular frame, codec, playback, WebM container, and recording pipeline. Base frame and software codec APIs run headlessly without Vulkan, Windowing, or PipeWire. Prefer the integrated high-level `sulfur_video_load*` / `sulfur_video_playback` and `sulfur_video_recording` APIs before manipulating raw encoders, decoders, or WebM packets directly.

## Targets, Packages, and Headers

| Capability | Bazel Target | SDK Package | Public Headers |
| --- | --- | --- | --- |
| Integrated Video Loader & Playback (WebM AV1 + Opus) | `//:sulfur_video_load` (`//:sulfur_video_playback`, `//:sulfur_format_webm_video`, `//:sulfur_format_webm_audio`) | `sulfur-format-video`, `sulfur-video-playback` | `<sulfur/video_playback.h>` |
| Video & Audio Recording to Seekable WebM (AV1 + Opus) | `//:sulfur_video_recording` | `sulfur-format-video` | `<sulfur/format/video/recording.h>` |
| Vulkan Graphics Video Texture Upload & Target Capture Bridge | `//:sulfur_graphics_video` | `sulfur-graphics-video` | `<sulfur/graphics_video.h>` |
| Base Frames, Frame Pools & Codec Context/Dispatch (headless) | `//:sulfur_video` | `sulfur-video` | `<sulfur/video.h>` |
| Software AV1 Codec (`libaom`) & WebM Container Mux/Demux | `//:sulfur_format_video_av1`, `//:sulfur_format_webm` | `sulfur-format-video` | `<sulfur/format/video/av1.h>`, `<sulfur/format/webm.h>`, `<sulfur/format/video/webm.h>` |
| Vulkan Video Hardware Queue / AV1 Profile / Format Discovery | `//:sulfur_video_vulkan` | `sulfur-video-vulkan` | `<sulfur/video_vulkan.h>` |

## 1. High-Level API: Integrated Playback & Graphics Presentation

### Load and Play Video (`<sulfur/video_playback.h>`)
```c
sulfur_video_playback *playback = NULL;
sulfur_status status = sulfur_video_load(location, &playback); /* File, URL, data:, or provider URI */
if (status == SULFUR_STATUS_SUCCESS) {
    status = sulfur_video_playback_play(playback, now_nanoseconds); /* CLOCK_MONOTONIC nanoseconds */
}

/* Each frame in update loop: */
sulfur_video_frame *frame = NULL;
status = sulfur_video_playback_update(playback, now_nanoseconds, NULL, &frame);
if (status == SULFUR_STATUS_SUCCESS && frame != NULL) {
    /* Present frame (e.g., sulfur_graphics_video_update), then release it: */
    sulfur_video_frame_release(frame);
}
```
- **Options**: Use `sulfur_video_load_with_options` / `sulfur_video_load_memory_with_options` (`sulfur_video_load_options`) to mute audio (`muted = true`), share a timed `sulfur_audio_context` (caller must keep it alive until playback is destroyed), or emit state transitions on `sulfur_video_playback_event_type()` to a `sulfur_event_context`.
- **Audio Controls**: Use `sulfur_video_playback_has_audio` to query a supported audio track, including on a muted load. Use `sulfur_video_playback_{set,get}_audio_gain` and `sulfur_video_playback_{set,get}_muted` to change or inspect playback. Gain is linear, defaults to 1, and persists across seeks and route changes. Initially muted playback can run without an audio output device. Unmuting it joins audio at the current media position.
- **Renderer Routing**: Use `sulfur_video_playback_set_audio_route` to borrow an Audio renderer and optional gain bus. Sulfur feeds a channel-based element and tracks its rendered progress. Pass the renderer output stream's clock to playback update when available and use the same frame origin for both. Pass a null renderer and bus to restore direct Audio output. Keep the renderer and bus alive until detaching or destroying playback, and serialize playback control and renderer operations.

- **Transport Controls**: `sulfur_video_playback_{play,pause,stop,seek,speed,loop,step}`, queries `get_state` (`STOPPED`, `PLAYING`, `PAUSED`, `BUFFERING`, `ENDED`), `backend`, `position`, `duration`. Seeking and looping reset integrated audio and video streams together. Changing speed adjusts audible playback pitch.

### Present on Vulkan & Capture Offscreen Targets (`<sulfur/graphics_video.h>`)
- **Playback Texture**: Create once with `sulfur_graphics_video_create(gfx, width, height, &gvid)`. When `sulfur_video_playback_update` returns a frame, wait for any prior render target referencing the texture (`sulfur_graphics_target_wait`), call `sulfur_graphics_video_update(gvid, frame)` (runs Vulkan compute YUV->RGBA conversion directly into a persistent GPU texture), and draw `sulfur_graphics_video_texture(gvid)` on 2D quads or 3D meshes (see [graphics.md](graphics.md)).
- **Recording Capture**: On a finished offscreen SDR render target of matching dimensions, pass `sulfur_graphics_video_capture_source(gvid, target)` to `sulfur_video_recording_capture`. Converts RGBA->YUV on Vulkan compute and reads planar YUV back for encoding.
- *Color Support*: BT.709 and BT.601 matrices, SDR transfer, full or limited range. HDR color conversion is not yet implemented.

## 2. High-Level API: Recording Video & Audio to WebM (`<sulfur/format/video/recording.h>`)

```c
sulfur_video_recording_configuration cfg;
sulfur_video_recording_configuration_default(&cfg);
cfg.video.frame.width = width;
cfg.video.frame.height = height;
cfg.video.frame.format = SULFUR_VIDEO_I420;
cfg.video.fps_numerator = 60;
cfg.video.fps_denominator = 1;
cfg.allow_fallback = true;
/* Optional 48 kHz Opus audio: configure cfg.audio and pass inputs.audio_source or inputs.audio_renderer */

sulfur_video_recording *rec = NULL;
sulfur_video_recording_create(&cfg, &inputs, output_path, &rec);

/* Per rendered offscreen frame (contiguous timestamps starting at 0 when audio input attached): */
sulfur_video_recording_capture(rec, sulfur_graphics_video_capture_source(gvid, target), pts_ns, dur_ns);

sulfur_status fin = sulfur_video_recording_finalize(rec); /* Always check finalize status! */
sulfur_video_recording_destroy(rec);
```
- **Explicit Offline Submission**: Use `sulfur_video_recording_submit_frame` (planar YUV / NV12 / P010, strictly increasing `timestamp_ns`) and `sulfur_video_recording_submit_audio` (up to 960 PCM frames at 48 kHz per call). If either returns `SULFUR_STATUS_RESOURCE_BUSY` (interleave queue full), advance the other track before retrying.
- Always treat any failure during recording or `sulfur_video_recording_finalize` as a failed output. Finalization writes final duration and seekable WebM cue entries.

## 3. A/V Presentation Timing & Synchronization

- **Integrated Playback**: Passing `NULL` for `active_audio` in `sulfur_video_playback_update(playback, now_nanoseconds, NULL, &frame)` lets Sulfur drive presentation automatically from the integrated Audio stream's clock (`CLOCK_MONOTONIC`).
- **External Audio Coordination**: For custom producers (`sulfur_video_playback_create_with_source` or manual `sulfur_video_playback_queue`), snapshot the active playback stream clock with `sulfur_audio_stream_get_clock` (see [audio.md](audio.md)) and pass `&audio_clock` to `sulfur_video_playback_update`, or compute frame actions directly with `sulfur_audio_video_sync` (`<sulfur/audio.h>`) returning `SULFUR_AUDIO_VIDEO_{HOLD,PRESENT,DROP}` and `presentation_ns`. Refresh the A/V anchor after every seek or discontinuity.

## 4. Vulkan Video Hardware Discovery & Automatic `libaom` Fallback

- **Backend Registry & Fallback (`<sulfur/video.h>`, `<sulfur/format/video/av1.h>`)**:
  - `sulfur_video_av1_context_create(&vctx)` (or `sulfur_video_context_create` + `sulfur_video_context_register`) registers available AV1 backends, including `sulfur_video_av1_software_backend()` (`libaom`).
  - `sulfur_video_encoder_create` / `sulfur_video_decoder_create` accept `preferred_backend` (or `NULL`) and `allow_fallback = true` so hardware/preferred selection falls back automatically to software `libaom` when unavailable. Inspect the chosen backend with `sulfur_video_{encoder,decoder,playback,recording}_backend`.
- **Vulkan Video Capability Discovery (`<sulfur/video_vulkan.h>`, `//:sulfur_video_vulkan`)**:
  - `sulfur_vulkan_video_discover(dev_ctx, dev_idx, &queues)` checks `VK_KHR_video_queue`, decode/encode queue extensions, `av1_decode_extension`, `av1_encode_extension`, `synchronization2`, and queue masks.
  - `sulfur_vulkan_video_get_av1(dev_ctx, dev_idx, &profile, &caps)` queries `VkVideoCapabilitiesKHR`, `max_level`, `decode_flags`, `rate_control_modes`, `coded_alignment`, `max_bitrate`, `max_quality_levels`.
  - `sulfur_vulkan_video_av1_formats(dev_ctx, dev_idx, &profile, usage, &count, formats)` enumerates supported DPB/output Vulkan image formats.
- **Current Implementation Limits** (check active checkout before assuming hardware encode/decode):
  - `<sulfur/video_vulkan.h>` currently implements device capability, profile, queue-family, and format discovery. Vulkan Video AV1 decode/encode sessions, mid-session hardware fallback, and hardware-backed decoded frames remain incomplete; the tested codec backend is software `libaom`.
  - WebM writer supports one AV1 video track and one 48 kHz Opus audio track.

## 5. Low-Level Escape Hatches: Frames, Pools, Raw Codecs & WebM

- **Frames & Pools (`<sulfur/video.h>`)**: Formats `RGB8`, `RGBA8`, `I420`, `I422`, `I444`, `NV12`, `I010`, `P010`, `I210`, `I410` (planar 10-bit uses low 10 bits; `P010` uses high 10 bits). Compute layout with `sulfur_video_frame_layout`; allocate via `sulfur_video_frame_create`, reuse via `sulfur_video_frame_pool_{create,acquire,destroy}`, or wrap external buffers via `sulfur_video_frame_wrap_native`. Manage reference counts with `sulfur_video_frame_{retain,release}`.
- **Direct Codec Loop**: `sulfur_video_encoder_{submit,receive,drain,configuration}` and `sulfur_video_decoder_{submit,receive,drain,reset}`.
- **Direct WebM Demux/Mux (`<sulfur/format/webm.h>`, `<sulfur/format/video/webm.h>`, `<sulfur/format/audio/webm.h>`)**: `sulfur_webm_reader_{open,open_file,open_memory,resolve}`, `select`, `next`, `seek`; typed stream adapters `sulfur_webm_video_stream_*` and `sulfur_webm_audio_stream_*`; writer `sulfur_webm_writer_{open_file,submit,finalize,destroy}` (packets must arrive in timestamp order; 10 µs timestamp scale). Use a separate `sulfur_webm_reader` per track for independent seeking.

## 6. Resource Lifetime & Thread-Safety Rules

- **Serialization**: Serialize all mutable calls on a `sulfur_video_playback`, `sulfur_video_recording`, `sulfur_video_encoder`, `sulfur_video_decoder`, `sulfur_video_frame_pool`, and `sulfur_graphics_video`.
- **Borrowed Data & Reference Counting**:
  - `sulfur_video_frame` is reference-counted (`retain`/`release`); CPU planes belong to the frame and are writable only with exclusive access. Always `sulfur_video_frame_release` every frame returned by `playback_update`, `playback_step`, or `decoder_receive`.
  - Encoded `sulfur_video_packet` bytes are borrowed until the next codec `submit`, `drain`, `reset`, or `destroy`. `sulfur_webm_packet` bytes are borrowed until the next `reader_next`. Memory-backed `sulfur_webm_reader` borrows its input buffer.
  - A custom `sulfur_video_playback_source` is owned by `playback` once created if `source.destroy != NULL`; its returned audio view must stay valid until the next `read_audio` or `seek`.
- **Strict Destruction Order**:
  1. Wait for any Graphics target sampling `sulfur_graphics_video_texture` (`sulfur_graphics_target_wait`) before updating or destroying `sulfur_graphics_video`.
  2. Destroy `sulfur_graphics_video` before `sulfur_graphics_context`.
  3. Finalize and destroy `sulfur_video_recording` before destroying any attached `audio_source` / `audio_renderer` or `sulfur_video_context`.
  4. Destroy `sulfur_video_playback` before destroying any borrowed `sulfur_audio_context` or `sulfur_event_context`.
  5. Release all outstanding `sulfur_video_frame`s before destroying their `sulfur_video_frame_pool`.
