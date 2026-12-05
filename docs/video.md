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
video with a Vulkan pixel readback. The pane player runs muted, preserves the
video aspect ratio, and accepts `--frames N` for finite runs. Use `--spatial` to map the persistent video texture onto a rotating 3D surface. The inspection
example can also run without a file to report AV1 queue discovery and backend
selection. Pass `--benchmark` after the cinematic output path to measure software
encoding and decoding, Vulkan conversion and drawing, and complete offscreen
recording throughput.

## Recording and playback contracts

- Register `sulfur_video_av1_software_backend()` with the Video context. Encode
  using planar YUV or NV12/P010 and submit RGB/RGBA through the Graphics video
  bridge when converting a render target. Video timestamps and durations are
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
- Use the WebM stream adapter to feed the bounded playback queue. Its reads may
  perform file I/O and software decoding. Applications can schedule those reads
  and provide the resulting frames to the presentation thread. Serialize
  operations on a playback instance. A playback update returns an owned frame
  when one is due, and enqueues lifecycle events when an Event context is set.
  A caller can supply the active Audio clock or use the monotonic clock for
  muted playback. The caller owns the audio stream and is responsible for
  reanchoring or flushing it on seek, pause, and loop transitions.
- Graphics converts SDR video using Vulkan compute and updates the same
  Graphics texture for successive frames of the same size. Upload and capture
  use staging through CPU-visible memory. Wait for the render target to retire
  submitted work before updating a texture that it referenced. The compiled
  conversion supports BT.709 and BT.601 matrices, supported SDR transfer
  characteristics, and full or limited range. It currently accepts unspecified
  chroma siting and BT.709 or unspecified primaries.

## Current limits

Vulkan Video provides device capability, profile, queue family, and format
queries. Vulkan AV1 sessions and codecs, hardware fallback from a running
session, and zero-copy GPU frame conversion remain incomplete. The tested
backend is libaom. X3D MovieTexture, integrated control of audio track playback,
HDR color conversion, and hardware-specific benchmarks
remain incomplete. The container writer supports one AV1 and one Opus track and
writes seekable files. The recorder uses 48 kHz input. The standalone Opus
packet encoder also accepts input rates supported by the existing Opus encoder.
