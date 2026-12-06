# Sulfur Video

The software pipeline records timestamped AV1 frames and optional Opus audio into
seekable WebM. The base frame and codec APIs run without Vulkan, windowing,
PipeWire, or an audio device.

## Examples

```bash
TMPDIR=/media/windows/tmp bazel run //examples/video:cinematic -- /media/windows/tmp/cinematic.webm
TMPDIR=/media/windows/tmp bazel run //examples/video:inspect -- /media/windows/tmp/cinematic.webm
TMPDIR=/media/windows/tmp bazel run //examples/video:play -- /media/windows/tmp/cinematic.webm
```

The cinematic renders 30 frames offscreen on a 60 FPS simulation timeline,
renders matching PCM through Audio's offline backend, and verifies the decoded
video with a Vulkan pixel readback. The windowed player plays audio when present,
preserves the video aspect ratio, and accepts `--frames N` for finite runs and
`--muted` for playback without an audio device. Use `--spatial` to map the
persistent video texture onto a rotating 3D surface. The inspection
example can also run without a file to report AV1 queue discovery and backend
selection. Pass `--benchmark` after the cinematic output path to measure software
encoding and decoding, Vulkan conversion and drawing, and complete offscreen
recording throughput.

## Recording and playback contracts

Load a location with `sulfur_video_load()` or encoded bytes with
`sulfur_video_load_memory()`. Locations use the shared asset resolver, including
local files, URLs, and registered providers. Memory loads copy the encoded input.
Use the options variants to mute audio, receive playback events, or share a
timed Audio context that outlives the playback instance. In Bazel link
`//:sulfur_video_load`. In the modular SDK link `sulfur-format-video` for
loading and playback. Link `sulfur-graphics-video` when using the Graphics
conversion and capture bridge.

Call `sulfur_video_playback_play()` and drive
`sulfur_video_playback_update(playback, monotonic_ns, NULL, &frame)` from the
application's update loop. Sulfur feeds the decoders and starts Audio output as
part of update. The Audio clock drives presentation and the player resets
both streams when seeking or looping. Release each returned frame. Serialize
operations on a playback instance. Changing the playback speed changes the pitch
of audible playback. Application-fed playback still accepts an external Audio
clock. A custom decoded source can use `sulfur_video_playback_create_with_source()`.
Its audio view must remain valid until the next audio read or seek. Playback
retains queued video frames and takes ownership of the source on successful creation
when a destroy callback is supplied.

Create a recorder with `sulfur_video_recording_create()`. Pass an
`audio_source` or `audio_renderer` in the optional recording inputs to capture
audio in the configured 48 kHz format. Keep the audio input alive through recording. For each completed offscreen
SDR target frame, pass the result of `sulfur_graphics_video_capture_source()` to
`sulfur_video_recording_capture()` with its timestamp and duration. The recorder
submits the captured frame and its PCM interval together. With an attached audio
input, start at time zero and use contiguous frame intervals. Finalize the recorder
when capture is complete. Explicit frame and audio submissions are available
for offline timelines and separately supplied streams.

- The encoder accepts planar YUV or NV12/P010. The Graphics video bridge
  accepts RGB/RGBA when converting a render target. Video timestamps and durations are
  unsigned nanoseconds. The software encoder requires increasing presentation
  timestamps and exposes one input's output at a time. If a caller omits a
  duration, the encoder derives one from the configured frame rate.
- CPU frame planes are writable while the caller has exclusive access. Planes
  belong to the frame. Retain a frame while sharing it and release every owned
  reference. Planar 10-bit formats store native-endian samples in the low ten
  bits. P010 stores samples in the high ten bits. Native wrappers retain an
  application-supplied handle and release it through the supplied callback. The
  owner serializes mutable operations, including pool destruction.
- An encoded packet is borrowed until the next submission, drain, reset, or
  destruction of its codec. A WebM packet is borrowed until the next read.
  Memory-backed WebM readers borrow their input. Asset-backed readers hold the
  resolver resource until destruction. File-backed readers load packet bytes
  incrementally and retain parsed block metadata subject to the configured limit.
- The WebM writer accepts packets in timestamp order and uses a 10 microsecond
  timestamp scale. Preserve Opus pre-skip in `OpusHead` and pass final discard
  padding on the last packet. Use a separate reader per selected stream for
  independent access. Successful finalization updates the duration and cue
  entries. Treat a failure from any recording operation as a failed output.
  The WebM audio adapter returns decoded Opus PCM with a 48 kHz sample position
  and applies pre-skip, seek preroll, and final discard padding.
- The recording API accepts timestamped frames and interleaved submissions of
  up to 960 PCM frames at 48 kHz per call. It reuses the existing Opus encoder
  and queues compressed packets to interleave the tracks. A submission can
  return `SULFUR_STATUS_RESOURCE_BUSY` before consuming input when its queue is
  full. Advance the other track before retrying. Finalize explicitly and then
  destroy the recording.
- Graphics converts SDR video using Vulkan compute and updates the same Graphics
  texture for successive frames of the same size. Converted playback pixels copy
  from the compute buffer directly to the texture. Capture copies the offscreen
  image directly to the compute input and reads back the converted YUV planes for
  software encoding. Wait for the render target to retire submitted work before
  updating a texture that it referenced. The conversion supports BT.709 and BT.601
  matrices, SDR transfer characteristics, full or limited range, unspecified chroma
  siting, and BT.709 or unspecified primaries.

## Current limits

Vulkan Video provides device capability, profile, queue family, and format
queries. Vulkan AV1 sessions and codecs, hardware fallback from a running
session, and hardware-backed decoded frames remain incomplete. The tested
backend is libaom. X3D MovieTexture, HDR color conversion, and hardware-specific
benchmarks remain incomplete. The container writer supports one AV1 and one Opus track and
writes seekable files. The recorder uses 48 kHz input. The standalone Opus
packet encoder also accepts input rates supported by the existing Opus encoder.
