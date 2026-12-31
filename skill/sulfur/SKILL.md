---
name: sulfur
description: Build native C23 applications, engines, and extensions with the modular Sulfur SDK. Use for Sulfur C23, Vulkan 2D/3D rendering, scenes, animation, compute, scientific math, physics simulation, Wayland and Win32 windowing, desktop UI, input, event loops, SXI signals, async script requests, audio, video, embedded scripting, sandbox workers, or media tasks.
---

# Sulfur C23 SDK

Sulfur is a modular, capability-based C23 application and engine SDK. Applications declare their intent, formats, and constraints; Sulfur resolves adapters, devices, memory placement, transfers, and Vulkan synchronization under the Sulfur Architectural Contract (`website/technical-reference.html#architectural-contract`).

Apply the core rules below on every task, then read **only** the `references/*.md` file(s) matching the active subsystem before writing code.

## Core Architectural & Best-Practices Rules

### 1. Highest-Level API First
Always choose Sulfur's highest-level, domain-native API before dropping down to lower-level primitives:
- **Scenes & 3D**: Use `sulfur_scene_load` (`<sulfur/format/scene_document.h>`) + `sulfur_graphics_scene_renderer` (`<sulfur/graphics_scene.h>`) before manual mesh/pipeline draws or format-specific parsers.
- **2D Visuals & UI**: Use `sulfur_visual_load` + `sulfur_graphics_draw_visual` for raster/SVG artwork, and `sulfur_ui` + `sulfur_pane` row/column layout before manual 2D quad batching or custom hit testing.
- **Audio & Video**: Use `sulfur_audio_load`, `sulfur_audio_sound`, `sulfur_audio_renderer` / `sulfur_scene_audio`, `sulfur_video_load`, and `sulfur_video_recording` before raw stream, buffer, codec, or container manipulation.
- **Escape Hatches**: Drop down to low-level `<sulfur/graphics.h>` draws, managed SPIR-V shaders, raw Vulkan interop, or explicit device/memory APIs **only** when a concrete requirement cannot be expressed at the higher level. Never add competing rendering engines, UI toolkits, or software rasterization fallbacks.

### 2. Math First, Compute Only When Necessary
Always use `<sulfur/math.h>` first for scalar, vector, matrix, quaternion, transform, coordinate, geometry, primitive/NURBS, reduction, statistics, sorting, compaction, FFT, convolution, ODE, hashing, and physics/field simulation work:
- Link `//:sulfur_math_native` (zero Vulkan/pthreads, `-lm` only) when context-free native Math suffices.
- Link `//:sulfur` and pass a `sulfur_math_context *` for bulk workloads—Sulfur Math already handles native CPU worker pools, device-resident multi-stage pipelines, and adaptive multi-device Vulkan scheduling automatically.
- Drop down to explicit `<sulfur/compute.h>` / `<sulfur/scheduler.h>` and custom precompiled SPIR-V shaders **only** when the workload requires specialized custom kernels that `<sulfur/math.h>` does not provide.

### 3. Subsystem Independence, Error Handling, and Resource Ownership
- **Minimal Dependencies**: Never initialize Windowing, Graphics, or Vulkan for headless or CPU-only tasks (`//:sulfur_math_native`, `//:sulfur_audio`, `//:sulfur_event`, `//:sulfur_runtime`, `//:sulfur_input`, `//:sulfur_scene`, or headless `//:sulfur_format_*` loaders).
- **Strict Status Checking**: Check every returned `sulfur_status` against `SULFUR_STATUS_SUCCESS` and report failures via `sulfur_status_string(status)`. Handle `SULFUR_STATUS_RESOURCE_BUSY` and `SULFUR_STATUS_UNSUPPORTED` explicitly.
- **Explicit Creation/Destruction Ordering**: Destroy resources in strict reverse dependency order. Never `free()` or `*_destroy()` borrowed handles (e.g., `sulfur_window_context_get_graphics`, `sulfur_window_get_default_pane`, `sulfur_runtime_get_events`, `sulfur_runtime_get_event_loop`).
- **GPU Synchronization Before Teardown**: End active frames (`sulfur_window_frame_end` / `sulfur_graphics_end`), invalidate retained direct panes (`sulfur_pane_invalidate`), and call `sulfur_graphics_target_wait(target)` before destroying active render targets, updating in-flight resources, or freeing custom Vulkan interop objects.
- **Lazy Graphics Device Init**: Always create at least one target (`sulfur_window_create`, `sulfur_graphics_offscreen_target_create[_hdr]`, or `sulfur_pane_create_virtual`) before creating GPU geometries, textures, meshes, environments, or shaders on a `sulfur_graphics_context`.
- **`*_destroy` Return Types**: Return `void` when teardown is infallible; return `sulfur_status` only when teardown can genuinely fail with an actionable status. Always check the declaration in the relevant header and capture/propagate `sulfur_status` when present. Never introduce a separate `*_close` before `*_destroy` solely to make `_destroy` return `void`.
- **`*_configuration` vs. `*_description`**: `*_configuration` configures behavioral settings or policies (often paired with `*_configuration_default`); `*_description` describes the shape/layout of a resource being allocated (e.g., buffers, compute programs, audio playback/capture streams). Public identifiers spell out `_configuration`, `_description`, `_information`, `_function`, trailing `_multiply`, and `_nanoseconds` / `_milliseconds` (function names and parameter names).
- **UI Rendering**: Draw an interface with `sulfur_ui_render_pane(ui, pane, NULL, NULL, NULL)` every frame. It reuses the last frame while nothing has changed, so applications need no dirty tracking. Manual control is described in [references/ui.md](references/ui.md).
- **Render Scale & Embed Constructors**: `sulfur_graphics_begin` and `sulfur_ui_render` both accept `float scale` (supporting fractional HiDPI scales and matching `sulfur_graphics_draw_visual` coordinates). In `<sulfur/embed.h>`, `sulfur_embed_context_create` takes a `const sulfur_embed_adapter *`, while `sulfur_embed_context_open` resolves a language by name (matching `sulfur_embed_load` / `sulfur_embed_load_memory`).
- **Growable capacity** — Design collections, queues and buffers to grow with the workload. Treat initial capacities as starting sizes. Avoid arbitrary fixed maximums. Check size arithmetic and allocation failures, and preserve existing data when growth fails. Make resource budgets configurable where practical. Document hard limits imposed by an ABI, protocol, hardware or security policy and enforce them explicitly. Test growth past the initial capacity and failure at a real limit.

### 4. Build, Verification, and Standards
- Use Bazel (Bzlmod) and C23 (`TMPDIR=/media/windows/tmp` on machines with small `/tmp`):
  ```bash
  TMPDIR=/media/windows/tmp bazel build //...
  TMPDIR=/media/windows/tmp bazel test //...
  ```
- Run targeted unit/integration tests while iterating, verify C changes under ASan/UBSan (`bazel test --config=asan <target>`), and enable Vulkan validation (`VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation`) for GPU work.
- Ordinary visual examples must open a native Wayland window, render with Vulkan, and support `--frames N` (plus `--headless` where appropriate). Claim visual verification only after pixel readback or direct inspection. Run `//tests/integration/math:math_architecture_test` whenever changing subsystem dependency boundaries.
- Apply the project C and Vulkan skills alongside this skill when writing C23 or SPIR-V/Vulkan code.

## On-Demand Subsystem Routing Table

Read **only** the reference file(s) required for the current task before writing code:

| Task / Subsystem | Reference File |
| --- | --- |
| Native & scheduled `<sulfur/math.h>`, geometry/primitives/NURBS, coordinate frames, rigid-body & field physics, and fallback `<sulfur/compute.h>` / `<sulfur/scheduler.h>` / `<sulfur/memory.h>` / `<sulfur/device.h>` | [references/math-compute.md](references/math-compute.md) |
| Unified 2D/3D `<sulfur/graphics.h>` (including `sulfur_graphics_draw_chart` line/step/scatter/bar charts), surfaces/materials/PBR/IBL/shadows/HDR, `<sulfur/scene.h>`, `<sulfur/format/scene_document.h>`, `<sulfur/graphics_scene.h>`, `<sulfur/animation.h>`, SVG/image visuals, and Wayland window/pane presentation (`<sulfur/window.h>`) | [references/graphics.md](references/graphics.md) |
| Batched field subscriptions, promises, futures, async providers and sandbox broker integration via `<sulfur/embed/runtime.h>` | [SXI guide](references/events-loop-time.md#sxi) |
| `<sulfur/event.h>` typed pub/sub & endpoint graphs, Linux `epoll`/`timerfd` `sulfur_event_loop` (in `<sulfur/event.h>`), shared `CLOCK_MONOTONIC`/stream clocks, and the 13-phase `<sulfur/runtime.h>` | [references/events-loop-time.md](references/events-loop-time.md) |
| `<sulfur/ui.h>` controls (buttons, checkboxes, radio/selection groups, switches, single and range sliders, text fields with numeric steppers/passwords/digit formats, dropdowns, collections, progress, modals/cards, file, color, and date/time selectors) and `sulfur_pane` row/column layout, decorations, and scrolling (`<sulfur/window.h>`, `<sulfur/ui/pane_decorations.h>`) | [references/ui.md](references/ui.md) |
| `<sulfur/input.h>` device discovery, keyboard/pointer/touch/controller events, per-window text sessions, `<sulfur/clipboard.h>`, and `SULFUR_INPUT_BACKEND_APPLICATION` virtual devices | [references/input.md](references/input.md) |
| `<sulfur/audio.h>`, `<sulfur/format/audio.h>`, resources/sources/sounds, real-time lock-free node graphs, channel/object/Ambisonics/HRTF/binaural rendering, acoustics/reverb/physical synthesis, `<sulfur/scene_audio.h>`, and PipeWire (`//:sulfur_audio_pipewire`) | [references/audio.md](references/audio.md) |
| `<sulfur/video.h>`, `<sulfur/video_playback.h>`, `<sulfur/format/video/recording.h>`, `<sulfur/graphics_video.h>`, Vulkan Video AV1 discovery (`<sulfur/video_vulkan.h>`), automatic `libaom` fallback, WebM mux/demux, and `sulfur_audio_video_sync` A/V timing | [references/video.md](references/video.md) |

## Release 0.26.1231

- **Automatic UI frame reuse**: Use `sulfur_ui_render_pane(ui, pane, NULL, NULL, NULL)` every frame; it reuses unchanged pane frames (including virtual panes) without application dirty flags. See [references/ui.md](references/ui.md).
- **Multilingual text shaping and RTL**: Load fonts with `sulfur_graphics_font_load`, configure ordered fonts and paragraph direction with `sulfur_ui_set_text_preferences` / `sulfur_graphics_set_text_preferences`, query shaped caret edges with `sulfur_graphics_font_positions`, override built-in labels with `sulfur_ui_configuration.widget_label`, and mirror layout with `sulfur_pane_layout.rtl`.
- **Windows isolated workers**: JavaScript, Python, Java, WebAssembly, and X3D scripts now run in AppContainer workers on x64 Windows (install the SDK where **ALL APPLICATION PACKAGES** has read/execute access).

## SXI in 0.26.1229

Read the [SXI guide](references/events-loop-time.md#sxi) before wiring a script to host state or async work. Create a `sulfur_sxi_scope` before script evaluation. Expose only authorized named endpoints. Publish portable values from the owner thread and receive one `sxi_receive(batch)` at `END_TICK` when updates are ready. Release subscription and completion tokens, and retire the scope on unload.

## Cross-Cutting Verification Sources

### Embedded scripts in SDK 0.26.1229

- Configure in-process WebAssembly with `sulfur_embed_webassembly_configuration.instruction_limit` from `<sulfur/embed/webassembly.h>`. Zero selects 10,000,000 instructions per exported call. Isolated workers use the default. WAMR meters translated instructions, so retest tight budgets with representative calls and allow room for translated code in `memory_limit_bytes`.
- Linux Python workers preload modules such as `json`, `dataclasses`, `datetime` and `statistics`. Use normal imports. Test in the worker because lazy imports and operations that open data files can fail after sandbox restrictions take effect.
- Treat host binding diagnostics as script-visible. Return a useful error message without credentials, private paths or internal host data. Test both a failed call and the fallback when the message is empty.

Embed script state: `sulfur_embed_state_capture(ctx, NULL, 0, &state, &report)` captures the script's own plain-data globals automatically (JavaScript global properties, Python module-level names; bindings, modules, functions and classes excluded); scripts define `sulfur_capture_state()` / `sulfur_restore_state(value)` for class instances, closures or JS `let`/`const`. Restore with `sulfur_embed_state_restore`; persist with `sulfur_embed_state_{encode,decode}`; release with `sulfur_embed_value_release`; check `report.unsupported`. Never register ordinary variables by hand.

For capabilities outside the 7 primary guides above (such as `<sulfur/embed.h>` scripting runtimes, `<sulfur/network.h>` HTTP/WebTransport, or `<sulfur/format/asset.h>` custom URI providers), inspect the authoritative headers in `include/sulfur/`, public targets in `BUILD.bazel`, SDK package definitions in `src/distribution/libraries.bzl`, and runnable examples in `examples/`. Always verify actual implementation coverage and limits in `src/`—a header declaration alone does not guarantee runtime support.
