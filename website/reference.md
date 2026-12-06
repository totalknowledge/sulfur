# API reference

[Browse the public C API by capability](api/index.html)

The reference displays the declarations from every public header in `include/sulfur`, including signatures, structures, enumerations and macros. Operation links below jump to their declarations.

## Resources

**Start with the capability loader.** A location can be a local path, supported URL or provider URI. For byte input use the corresponding memory operation and preserve its origin when the API accepts a source location.

**Foundational API.** With `<sulfur/format/asset.h>` and `sulfur-network`, [register a provider]({{api:sulfur_asset_provider_register}}) once per URI scheme or use [the bounded resolver]({{api:sulfur_asset_resolve}}) for direct byte retrieval. A provider receives a containing source, resource URI and byte budget. It returns immutable bytes and optionally their effective location. Callbacks can run concurrently. Retain provider state until successful unregistration and release direct resolver results through the Asset API.

**Specialized API.** Use individual parsers and image decoders for format metadata, inspection or adapter-specific configuration. [Location and ownership guide](technical-reference.html#resource-loading)

## Math

**Start with native Math.** The `sulfur-math` package exposes operations such as [vector dot products]({{api:sulfur_vec3f_dot}}). See the [working example](getting-started.html#run-native-math).

**Foundational API.** Select scalar and bulk operations from `<sulfur/math.h>` or an appropriate subheader. Match the documented precision and output storage. Coordinate conventions and transformations are available through Math, including double-precision TRS decomposition. Use `sulfur-compute` for Math contexts and scheduled operations that require it. [Math and algorithm options](technical-reference.html#mathematics-library)

## Execution

**Start with adaptive Math.** Call a reusable mathematical operation before preparing a custom shader. Use a Math execution context when a workload benefits from automatic strategy selection.

**Foundational API.** In `sulfur-compute`, [prepare a program]({{api:sulfur_compute_prepare}}) from a declared SPIR-V program and [create buffers]({{api:sulfur_buffer_create}}) by usage and memory properties. Sulfur chooses the computational device. Destroy a pipeline before its program and keep dispatch resources valid through completion. For compatible host workloads use [Scheduler]({{api:sulfur_scheduler_execute}}). [Compute lifecycle](technical-reference.html#compute-execution)

**Specialized API.** Use Device discovery and capability statistics for diagnostics and benchmarking. Keep Graphics interoperability within its documented synchronization contract.

## Scene

**Start with [sulfur_scene_load]({{api:sulfur_scene_load}})** in `<sulfur/format/scene_document.h>` with `sulfur-format-scene`. Pass a location and receive an owned document on success. For bytes, [load from memory]({{api:sulfur_scene_document_load_memory}}) with a source when needed for references. Use the diagnostic and configuration variants for detailed failures and adapter-specific settings.

**Foundational API.** Create an instance from the document and optionally a runtime to advance behavior. Destroy the runtime before the instance and the document last. Keep step timestamps monotonic. Use [independent clip playback]({{api:sulfur_scene_document_runtime_set_animation}}), [scoped occurrence lookup]({{api:sulfur_scene_instance_find_occurrence}}) and [a visibility override]({{api:sulfur_scene_instance_set_hidden}}). Scene supplies camera framing and converts known coordinate conventions at composition. Native Scene, neutral Mesh and Animation are grouped in `sulfur-scene`.

**Specialized API.** Use format adapters for source-specific records or options. [Scene runtime, diagnostics and permissions](technical-reference.html#format-independent-scene-documents) · [glTF data guide](gltf-phase1-api.html) · [glTF material guide](gltf-phase3-api.html)

## Graphics

**Start with [loading a visual]({{api:sulfur_visual_load}})** in `<sulfur/format.h>`. Draw it with [sulfur_graphics_draw_visual]({{api:sulfur_graphics_draw_visual}}) in `<sulfur/graphics.h>` inside an active frame. Load with `sulfur-format-svg`, draw with `sulfur-graphics-svg` and destroy the visual with `sulfur_visual_destroy`.

**Foundational API.** Use `sulfur-graphics` for Vulkan targets, textures, draw state, native font rendering and mesh upload. Pass an evaluated Scene instance to the [Scene renderer]({{api:sulfur_graphics_scene_renderer_create}}). Match a Graphics state push with pop or discard on the same active target. Keep context and target resources alive until pending work and retained frame references are released. [Graphics state, rendering and interoperation](technical-reference.html#graphics)

**Specialized API.** Use SVG element rendering for authored element selections and the Graphics-Video bridge for video textures and capture.

## Desktop

**Start with an existing pane or target.** Create a [virtual pane]({{api:sulfur_pane_create_virtual}}) with `sulfur-pane`, or a native window with `sulfur-window`. Both use `<sulfur/window.h>`. Add `sulfur-ui` to create controls and apply [generic artwork]({{api:sulfur_ui_control_set_skin}}).

**Foundational API.** Arrange panes with layout operations and use input events or polling. Keep borrowed targets and artwork valid for their documented consumers. Dispose of GPU resources before destroying the Window or Graphics context. [Windowing guide](technical-reference.html#windowing) · [Pane layout](technical-reference.html#pane-layout)

## Audio

**Start with [sulfur_audio_load]({{api:sulfur_audio_load}})** in `<sulfur/format/audio.h>` and `sulfur-format-audio`. An opened decoder owns its resources. Decode to PCM, release the decoder at teardown, and keep buffer views valid during use.

**Foundational API.** In `sulfur-audio`, create a context and [open playback]({{api:sulfur_audio_playback_create}}) or capture with a negotiated stream description. Linux playback discovers the installed PipeWire companion. Destroy streams before their context. Use the graph, mixer and offline renderer for custom audio processing, and keep allocations and blocking operations outside real-time callbacks. [Audio lifecycle, clocks and formats](technical-reference.html#audio)

**Specialized API.** Select a codec or backend explicitly only when that specific behavior is part of the application.

## Video

**Start with [sulfur_video_load]({{api:sulfur_video_load}})** in `<sulfur/video_playback.h>` and `sulfur-format-video`. Start playback, update with a monotonic clock and release returned frames. The integrated source coordinates its audio during playback, seek and loop. Destroy playback before any borrowed audio context.

**Foundational API.** Use video frames and codec-independent playback for custom producers. [Create a recording]({{api:sulfur_video_recording_create}}) in `<sulfur/format/video/recording.h>` with optional Audio inputs. Capture timestamped frames or submit them directly. Finalize the recording before destroying it.

**Specialized API.** Use the Graphics-Video bridge, WebM packets and AV1 or Opus interfaces when operating at those boundaries. [Playback and recording guide](video.html)

## Embed

**Start with [sulfur_embed_load]({{api:sulfur_embed_load}})** in `<sulfur/embed.h>` and `sulfur-embed`. Provide a trusted script location, or bytes plus a language identifier. Install the corresponding language companion. For bindings before execution use [sulfur_embed_context_open]({{api:sulfur_embed_context_open}}), then register common bindings.

**Foundational API.** Inspect errors with diagnostics, release runtime-owned values before context destruction, and perform ordinary context operations on its owner thread. An execution failure can leave a context for inspection and cleanup. Use host-owned policies and dedicated workers for restricted execution. [Permissions and worker lifecycle](technical-reference.html#execution-policy-and-linux-workers)

**Specialized API.** Use adapter-specific artifact, policy or configuration APIs when required by the host.

## Network

**Start with resource loading.** Ordinary consumers pass a URL to the relevant Sulfur loader.

**Foundational API.** Use `<sulfur/network.h>` and `sulfur-network` for HTTP limits, request result ownership and cancellation. Use `<sulfur/webtransport.h>` with the optional WebTransport companion for sessions, streams and datagrams. [HTTP and WebTransport](technical-reference.html#http-and-https-client)

## Core

Use `sulfur-core` for statuses, events, the optional Runtime and native scheduling. Report fallible operations using [sulfur_status_string]({{api:sulfur_status_string}}). A context or event loop can be used independently when its capability is needed. Preserve handler and payload lifetimes where events are queued. The generated SDK header included by `<sulfur/version.h>` exposes `SULFUR_VERSION_MAJOR`, `SULFUR_VERSION_YEAR`, `SULFUR_VERSION_MONTH`, `SULFUR_VERSION_DAY` and `SULFUR_VERSION_STRING` from the module version. [Event and Runtime lifecycle](technical-reference.html#event-system-and-runtime)

## Loading and ownership contracts

| Operation | Contract |
| --- | --- |
| [sulfur_scene_load]({{api:sulfur_scene_load}}) | The caller owns the loaded document. Destroy it after its runtimes and instances. Use the location or memory variants for diagnostics, adapter settings or existing bytes. |
| [sulfur_visual_load]({{api:sulfur_visual_load}}) and [sulfur_visual_load_memory]({{api:sulfur_visual_load_memory}}) | Destroy the returned visual with `sulfur_visual_destroy`. The optional source of a memory load lets SVG references resolve against their origin. |
| [sulfur_graphics_draw_visual]({{api:sulfur_graphics_draw_visual}}) | Record a draw in an active frame using the target's coordinates for the destination rectangle. |
| [sulfur_audio_load]({{api:sulfur_audio_load}}) and [sulfur_audio_load_memory]({{api:sulfur_audio_load_memory}}) | Destroy the owned decoder with `sulfur_audio_decoder_destroy`. The memory loader copies the encoded bytes. Use `sulfur_audio_decoder_load` when specifying an encoded byte limit. |
| [sulfur_video_load]({{api:sulfur_video_load}}) and [sulfur_video_load_memory]({{api:sulfur_video_load_memory}}) | Load WebM with AV1 and optional Opus. Start the owned player with `sulfur_video_playback_play`, advance with `sulfur_video_playback_update` and release it with `sulfur_video_playback_destroy`. |
| [sulfur_embed_load]({{api:sulfur_embed_load}}) and [sulfur_embed_load_memory]({{api:sulfur_embed_load_memory}}) | Location loads identify the language by suffix. Memory loads accept a language identifier and source bytes or a compatible artifact. Destroy any returned context on its owner thread, including one returned for diagnostics after an execution error. |
| [sulfur_font_load]({{api:sulfur_font_load}}) | Destroy the owned font with `sulfur_font_destroy`. Use `sulfur_font_create` for bytes. |
| [sulfur_compute_prepare]({{api:sulfur_compute_prepare}}) | Keep the validated program alive until its pipeline is destroyed. Sulfur checks compatible devices and their limits at execution time. |
| [sulfur_buffer_create]({{api:sulfur_buffer_create}}) | Describe the byte size, usage and placement constraints. Release the owned buffer with `sulfur_buffer_destroy`. |

## Detailed technical guides

The [technical reference](technical-reference.html) preserves the original subsystem guides, conformance notes, examples and measured results. See also [Video](video.html), [glTF and GLB inspection](gltf-phase1-api.html) and [glTF and GLB materials](gltf-phase3-api.html).
