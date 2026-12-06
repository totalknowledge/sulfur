# Build Targets and SDK Packages

Use Bazel with Bzlmod and C23. Check `BUILD.bazel` for public targets, `MODULE.bazel` for versions, `src/distribution/libraries.bzl` for SDK library ownership and dependencies, and `tools/distribution/distribution.py` for generated pkg-config metadata. A Bazel alias can map to an existing library in the SDK.

## Link the capability you use

Each SDK package in the table resolves to a correspondingly named `libsulfur-<subsystem>` archive and shared library. The table lists public Bazel entry points for ordinary applications and SDK pkg-config names. The SDK can group several Bazel targets.

| Capability | Main public headers relative to `sulfur/` | Bazel targets | SDK pkg-config |
| --- | --- | --- | --- |
| Status, events, input, app runtime and native Scheduler | `status.h`, `event.h`, `input.h`, `runtime.h`, `scheduler_native.h` | `//:libsulfur_core`, `//:sulfur_event`, `//:sulfur_input`, `//:sulfur_runtime`, `//:sulfur_scheduler_native` | `sulfur-core` |
| Native Math and geometry | `math.h`, `math/*.h` | `//:sulfur_math_native` | `sulfur-math` |
| Adaptive Math, Device, Memory, Compute and Scheduler | `math.h`, `device.h`, `memory.h`, `compute.h`, `scheduler.h` | `//:sulfur` | `sulfur-compute` |
| Asset providers, HTTP and HTTPS | `format/asset.h`, `network.h` | `//:sulfur_format_asset`, `//:sulfur_network` | `sulfur-network` |
| Scene, Mesh, Animation, appearance and native font processing | `scene.h`, `mesh.h`, `animation.h`, `appearance.h`, `text.h` | `//:sulfur_scene`, `//:sulfur_mesh`, `//:sulfur_animation`, `//:sulfur_appearance`, `//:sulfur_text` | `sulfur-scene` |
| Image storage and pixel access | `format/image.h` | `//:sulfur_image` | `sulfur-image` |
| Raster decoding, including KTX2 | `format/image.h` | `//:sulfur_format_image` | `sulfur-format-image` |
| Visual loading and CPU SVG document parsing | `format.h`, `format/svg.h` | `//:sulfur_format_visual`, `//:sulfur_format_svg` | `sulfur-format-svg` |
| Generic scene loading and runtime | `format/scene_document.h` | `//:sulfur_format_scene_document` | `sulfur-format-scene` |
| Model-only loading and inspections | `format/model.h`, `format/gltf.h`, `format/obj.h`, `format/fbx.h` | `//:sulfur_format_model`, `//:sulfur_format_gltf`, `//:sulfur_format_obj`, `//:sulfur_format_fbx` | `sulfur-format-model` |
| Optional X3D scene adapter | `format/x3d.h`, `format/x3d_static_scene.h` | `//:sulfur_format_x3d_static_scene`, `//:sulfur_format_x3d` for XML parsing | `sulfur-format-x3d` |
| Rendering, Mesh and Scene renderer | `graphics.h`, `graphics_mesh.h`, `graphics_scene.h` | `//:sulfur_graphics`, `//:sulfur_graphics_mesh`, `//:sulfur_graphics_scene` | `sulfur-graphics` |
| Draw visual resources and SVG | `graphics.h`, `graphics_svg.h` | `//:sulfur_graphics_visual`, `//:sulfur_graphics_svg` | `sulfur-graphics-svg` |
| Video display and capture bridge | `graphics_video.h` | `//:sulfur_graphics_video` | `sulfur-graphics-video` |
| Virtual panes and pane layout | `window.h` | `//:sulfur_pane` | `sulfur-pane` |
| Native Wayland windows | `window.h` | `//:sulfur_window` | `sulfur-window` |
| Controls and UI artwork | `ui.h`, `ui/*.h` | `//:sulfur_ui` | `sulfur-ui` |
| Audio streams, buffers, DSP, graphs and offline rendering | `audio.h`, `audio/*.h` | `//:sulfur_audio` | `sulfur-audio` |
| Linux system playback and capture | `audio.h` | `//:sulfur_audio_pipewire` | `sulfur-audio-pipewire` |
| Encoded audio loading and standalone Opus | `format/audio.h`, `format/audio/opus.h` | `//:sulfur_format_audio`, `//:sulfur_format_audio_opus` | `sulfur-format-audio`, `sulfur-format-opus` |
| Audio emitters attached to a Scene | `scene_audio.h`, `scene_acoustics.h` | `//:sulfur_scene_audio` | `sulfur-scene-audio` |
| Video frames and codec-neutral playback | `video.h`, `video_playback.h` | `//:sulfur_video`, `//:sulfur_video_playback` | `sulfur-video`, `sulfur-video-playback` |
| Integrated video loading, recording and WebM/AV1 | `video_playback.h`, `format/video/recording.h`, `format/webm.h`, `format/video/av1.h` | `//:sulfur_video_load`, `//:sulfur_video_recording`, `//:sulfur_format_webm`, `//:sulfur_format_video_av1` | `sulfur-format-video` |
| Vulkan Video discovery | `video_vulkan.h` | `//:sulfur_video_vulkan` | `sulfur-video-vulkan` |
| Embed, typed bindings and worker policies | `embed.h`, `embed/*.h`, `execution_policy.h`, `sandbox.h` | `//:sulfur_embed`, `//:sulfur_embed_runtime`, `//:sulfur_embed_sandbox`, `//:sulfur_execution_policy`, `//:sulfur_sandbox` | `sulfur-embed` for Embed and worker integration, `sulfur-core` for execution policy |
| Script language availability | `embed.h` for the generic API | `//:sulfur_embed_javascript`, `//:sulfur_embed_python`, `//:sulfur_embed_webassembly`, `//:sulfur_embed_java` | `sulfur-embed-javascript`, `sulfur-embed-python`, `sulfur-embed-webassembly`, `sulfur-embed-java` |

Use `sulfur_mesh` for Mesh and `sulfur_format_mesh` when maintaining compatibility includes. Direct Graphics can create textures using neutral Image storage and has no dependency on the model parsers or audio and video codecs. Add raster decoding, visual drawing, scene loading or the Graphics-Video bridge only for those operations. The generic Scene loader uses the model package and discovers the X3D adapter when available. A GLB-only consumer does not need X3D, Embed or Scene Audio. The Pane package exposes the existing virtual pane and layout operations without Wayland. The UI target can work on virtual panes.

## Consume from an external Bazel workspace

Match the Sulfur dependency version to `MODULE.bazel`. For the verified checkout, add these declarations and depend on a public target such as `@sulfur//:sulfur_math_native` in the application rule.

```starlark
bazel_dep(name = "sulfur", version = "0.26.1206")
local_path_override(module_name = "sulfur", path = "/path/to/sulfur")
```

Use the repo's pinned toolchain and the C23 release configuration. CPU-only code can use native Math and CPU parsers without invoking `glslc`. Vulkan features use the configured loader, ICD and the repo's Vulkan SDK tools. The native Window target uses Wayland client libraries, xkbcommon, the system protocol XML and `wayland-scanner`. Find current prerequisites and build flags in the [README](../../../website/guides/technical-reference.md#building) and `.bazelrc`.

## Stage and consume the Linux SDK

```bash
./scripts/distribute --subsystem format-scene --output /path/to/sdk
export PKG_CONFIG_PATH=/path/to/sdk/lib/pkgconfig
cc -std=c23 app.c $(pkg-config --cflags --libs sulfur-format-scene) -o app
```

Configure the runtime loader to find the staged libraries. Supply `--subsystem` again to request extra capabilities. Dependencies stage automatically. Omit selection for the default bundle. `sulfur` is the primary modular aggregate and `sulfur-format` is the pkg-config aggregate for all format groups. Use `./scripts/distribute --monolithic` and `monolithic/lib/pkgconfig` with package `sulfur-monolithic` for the optional bundled library. Use one linkage model per process. Monolithic Embed adapters and PipeWire remain separate `sulfur-monolithic-embed-*` and `sulfur-monolithic-audio-pipewire` companions.

For static consumers use `pkg-config --static` and select actual archives or stage with `--static-only`. Install `sulfur-format-x3d` for shared adapter discovery or include it on the static link line. Include a language adapter package when linking it statically. The package metadata retains registration symbols. For native audio include the PipeWire companion in the installation or keep it linked when doing explicit backend work. Offline processing can use Audio alone.

The SDK carries headers, versioned ELF libraries, regular static archives, checksums, license notices and workers for selected adapters. Python and Java need their external runtimes with the matching ABI. The CPython free-threaded SDK selection uses `--python-abi free_threaded`. Use the selected adapter worker for isolated scripts. See the [SDK README section](../../../website/guides/technical-reference.md#linux-sdk-distribution) for runtime search paths, workers and current external prerequisites.

For SDK changes build the actual distribution and run `tools/distribution/validate_distribution.py` and `tools/distribution/test_distribution.py` with matching staging and runtime settings. The consumer tests verify modular and monolithic shared/static linkage, scoped GLB loading, virtual panes and video.

## Optional WebTransport SDK

Explicitly build `//:sulfur_network_webtransport` or stage with
`scripts/distribute --subsystem network-webtransport`. Bazel fetches the
checksum-pinned stack and builds OpenSSL 3.5 LTS shared libraries in its own
output tree. Use the OpenSSL provider and verified hostname and chain checks.
Keep backend headers private. Stage the separate shared and static adapter
with Picoquic and Picotls notices. Keep `libcrypto.so.3` external and rely on the
deployment environment for the runtime. Default builds and SDKs omit the
backend. With `--monolithic`, the selected adapter remains a separate
companion. Run `bazel test //:webtransport_test` and the distribution
consumer checks before reporting completion.


Drive each endpoint and its child handles on a single owner thread. Use
`sulfur_webtransport_endpoint_poll` or attach to a borrowed Event Loop.
Subscribe to `sulfur_webtransport_event_type` and drain indicated accepts
and receive queues. Detach before destroying the loop. Destroy individual
streams before sessions and sessions before endpoints. Endpoint destruction
on the owner thread detaches automatically and releases remaining children.
Keep driving the endpoint after `sulfur_webtransport_session_shutdown` so
open stream halves can finish and the close capsule can reach the peer.
Read stream state and diagnostics before destroying terminal handles.

Either peer can open reliable bidirectional or unidirectional byte streams.
Use returned byte counts for partial writes and a successful zero-byte read
for FIN. `SULFUR_STATUS_RESOURCE_BUSY` means the operation should wait for
readiness. Check direction and the independent send and receive states.
Query the outgoing datagram payload limit and preserve packet boundaries.
Use expiring datagrams for latency-sensitive messages. Set limits and deadlines
with `sulfur_webtransport_endpoint_create_with_options`. Its defaults include
32 streams, 32 KiB per direction, 4 MiB per session, 32 MiB per endpoint and
32 entries in each datagram queue. QUIC credit bounds receive buffering and
adapter byte budgets include retained handles. Use the authorization callback
alongside verified TLS, route and Origin enforcement. The request spans are
borrowed during the callback. Browser Origin enforces an origin policy.

Link `//:sulfur_audio_opus_webtransport` and include
`<sulfur/format/audio/opus_webtransport.h>` to carry audio data as expiring
`SAO1` datagrams. The bridge borrows a WebTransport session, a dedicated
bidirectional stream for reliable track control, and an Opus receiver for
each accepted track ID. Serialize network I/O and packet routing outside
real-time callbacks and advance media time for consumed packets dropped
under backpressure. Use existing Audio decoding, jitter buffering, spatial
rendering, and playout. Stage with `--subsystem network-webtransport-audio`
and run `bazel test //:webtransport_audio_test` plus the installed SDK checks.
The headless `//examples:webtransport` target demonstrates both drive modes.


For bridge-managed Opus tracks, use `sulfur_audio_opus_webtransport_create_negotiated`
with a limit covering pending and accepted tracks in both directions. Exchange
`HELLO` on each peer before offering a track. Register its borrowed sender
with `offer` and bind the matching borrowed receiver before accepting. Keep
IDs increasing in each direction. An in-session timeline discontinuity uses
`STOP` and a fresh ID. Reconnection begins with a new authorized WebTransport
session and a new bridge. Each peer makes its own track acceptance decisions.
Run control, capture packetization and network receive on the owner thread,
outside the real-time device callback.

Publish correlated media frame and monotonic samples with `publish_clock`.
Use clocked `playout` with the local playback clock, advance by the returned
frame count and use `video_sync` for video timestamps on the same media
timeline. The bridge uses the existing Opus jitter window, Audio resampler,
A/V scheduling helper, and renderer. Run `//examples:webtransport_audio` in
polling or Event Loop mode and use `//benchmarks:webtransport_audio_benchmark`
with `-c opt` for end-to-end loopback measurements.
