# Testing and Benchmarking Guide

Consult `.agents/context/testing-standards.md`, `.agents/skills/c/SKILL.md`, and `.agents/skills/vulkan/SKILL.md` alongside this reference when adding or running tests and benchmarks.

## 1. Unit Tests vs Integration Tests

Sulfur separates tests into `tests/unit/` (isolated, deterministic, **no physical GPU or Wayland compositor required**) and `tests/integration/` (hardware/driver/offscreen Vulkan/Wayland boundaries):

| Subsystem | Unit Tests (`bazel test ...`) | Integration Tests (`bazel test ...`) |
| --- | --- | --- |
| **Device / Memory / Compute / Scheduler** | `//tests/unit:device_test`, `:memory_test`, `:compute_test`, `:scheduler_test` *(use `*_internal_headers` to mock/test edge cases without hardware)* | `//tests/integration:device_test`, `:memory_test`, `:compute_test`, `:scheduler_test` |
| **Math / Coordinates / Primitives / Architecture** | `//tests/unit/math:math_test`, `:coordinate_test`, `:primitive_test`, `:native_contract_test`, `:full_native_contract_test` | `//tests/integration/math:math_test`, `:native_header_smoke` (C++17 header compat), `:math_architecture_test` |
| **Scene & Animation** | `//tests/unit/scene:scene_test`, `//tests/unit/animation:coordinate_animation_test` | Covered via `//tests/integration/format:fbx_graphics_test` and `:lighting_test` |
| **Formats (Image, Mesh, OBJ, FBX, SVG, X3D)** | `//tests/unit/format:image_test`, `:jpeg_test`, `:mesh_test`, `:obj_test`, `:fbx_test`, `:svg_test`, `:x3d_test`, `:x3d_static_scene_test` *(plus manual libFuzzer binary `//tests/unit/format:jpeg_fuzz`)* | `//tests/integration/format:image_graphics_test`, `:obj_graphics_test`, `:fbx_graphics_test`, `:svg_graphics_test`, `:lighting_test` |
| **Event, Runtime & Input** | `//tests/unit:event_test`, `:runtime_test`, `//tests/unit/input:input_test` | `//tests/integration/input:event_loop_test`, `:runtime_test` |
| **Windowing & UI** | `//tests/unit:window_test`, `//tests/unit/ui:button_test`, `:checkbox_test`, `:slider_test` | `//tests/integration/window:window_test`, `//tests/integration/ui:ui_render_test`, `:slider_render_test`, `//tests/integration/graphics:graphics_demo_test`, `//tests/integration/graphics:visual_examples_test` |
| **Embedded Languages** | `//tests/unit/embed:embed_test` | `//tests/integration/embed:runtime_test`, `:adapters_test`, `:sandbox_test` *(also test workers with `--define sulfur_python=free_threaded`)* |
| **Audio** | `//tests/unit/audio:audio_test`, `:buffer_test` *(private test backend, malloc/calloc/realloc OOM)* | `//tests/integration/audio:pipewire_test` *(discovery, two quiet 0.25 s playback tones, clock rate check and a scheduled tone; needs `--test_env=XDG_RUNTIME_DIR`; skips otherwise; `SULFUR_TEST_REQUIRE_PIPEWIRE=1` to require)* |
| **Benchmark Harness Self-Test** | `//benchmarks:benchmark_test` | — |

## 2. Testing Conventions and Special Verification Patterns

Use `//tests/integration/format:x3d_hygiene_test` for gallery asset policy.
Live HTTP checks use the explicit manual target
`//tests/integration/graphics:x3d_network_test`. Use the synthetic X3D unit
fixtures for deterministic parser and runtime verification.

1. **cmocka Unit Tests**:
   - Unit tests link `@cmocka//:cmocka` and verify valid inputs, `NULL`/out-of-range/overflow arguments, partial initialization cleanup, and repeated create/destroy lifecycles.
   - **Allocation-failure & resource-limit tests**: Targets such as `//tests/unit/math:primitive_test`, `//tests/unit/format:mesh_test`, and `//tests/unit/scene:scene_test` use linker symbol wrapping (`-Wl,--wrap=malloc`, `-Wl,--wrap=calloc`, `-Wl,--wrap=realloc` with `linkstatic = True` on Linux) to deterministically inject OOM failures at every allocation site and verify leak-free rollback!
2. **Native vs Full Math Contract Parity**:
   - `tests/unit/math/native_contract_test.c` is compiled twice—once against `//:sulfur_math_native` (`native_contract_test`) and once against `//:sulfur` (`full_native_contract_test`)—while `//tests/integration/math:math_architecture_test` inspects `readelf`/`nm`/`ldd` to prove zero Vulkan linkage in native targets and zero duplicate symbol definitions in combined binaries. Run `:math_architecture_test` whenever changing Math/Scene/Graphics/Format `BUILD.bazel` boundaries!
3. **CPU vs GPU Numerical Parity & Offscreen Pixel Readback**:
   - Compute and Math integration tests compare scheduled/Vulkan outputs against native reference implementations using explicit tolerances (`sulfur_math_approx_equal_f32/f64`, e.g., `2e-5` for CPU vs Vulkan mesh deformation).
   - Graphics integration tests (`svg_graphics_test`, `obj_graphics_test`, `fbx_graphics_test`, `lighting_test`, `ui_render_test`, `slider_render_test`) render into headless `sulfur_graphics_offscreen_target_create[_hdr]` targets and inspect pixels via `sulfur_graphics_target_read_rgba8` / `_read_rgba32f`. Never claim visual verification without inspecting pixels or running readback checks!
4. **Distinguishing Test Failures from Environment-Dependent Skips**:
   - `.bazelrc` sets `test --cache_test_results=no` so hardware tests always run live.
   - When no Vulkan ICD (`SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION` / `NO_PHYSICAL_DEVICES`) or no Wayland compositor is present, integration tests print an explicit skip message (visible via `--test_output=all`) and exit `0` rather than failing or faking hardware coverage.
   - **Visual test ownership**: Integration tests, shared runners, review tools, and the shared visual command-line options live under `tests/integration/`. The demonstration applications live under `examples/` and use `//tests/integration:visual_options` for shared options. The interactive runner is `//tests/integration/graphics:visual_review`.
   - **Wayland visual suite**: `bazel test //tests/integration/graphics:visual_examples_test --test_output=all` runs offscreen readback checks by default; to run the two-frame native Wayland surface submission checks across the registered visual examples, point `SULFUR_TEST_WAYLAND_DISPLAY` at an isolated compositor socket:
     ```bash
     bazel test //tests/integration/graphics:visual_examples_test --strategy=TestRunner=local \
       --test_env=SULFUR_TEST_WAYLAND_DISPLAY=/tmp/private-wayland --test_output=all
     ```
5. **Sanitizers & Vulkan Validation Layers**:
   - Run `bazel test --config=asan <target>` (ASan + UBSan) on modified C code.
   - Run `bazel test --config=tsan <unit_target>` on multithreaded CPU/Event/Runtime/Input unit tests *(external GPU Vulkan drivers are incompatible with TSan)*.
   - Enable Khronos `VK_LAYER_KHRONOS_validation` (and synchronization validation) via `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation` when testing Vulkan compute or graphics changes; investigate and fix all validation errors rather than suppressing them.

## 3. Performance Benchmarks (`benchmarks/`)

Always build and run benchmarks with **`--config=release` (or `-c opt`)**! Never introduce automatic CPU/GPU threshold constants without empirical measurements from the benchmark suite.

### Unified 5-Backend Computational Suite (`//benchmarks:benchmark`)
Compares five isolated backends on identical deterministic inputs with numerical verification:
1. `native-single` — Single-threaded C23 reference
2. `native-multi` — Multithreaded C23 POSIX worker pool
3. `raw-vulkan` — Zero-Sulfur Vulkan 1.0 baseline
4. `sulfur-compute` — Explicit Sulfur Device/Memory/Compute using the same SPIR-V
5. `sulfur-math` — Public `<sulfur/math.h>` adaptive execution

```bash
bazel build --config=release //benchmarks:benchmark
./bazel-bin/benchmarks/benchmark --list
./bazel-bin/benchmarks/benchmark matrix sorting convolution --size medium --repeat 5
./bazel-bin/benchmarks/benchmark primitive-sphere coordinate-geodetic shared-machinery \
  --backend native-single --size large --repeat 10 --json results.json
```
- Size presets: `small | medium | large | extreme`; flags include `--backend`, `--precision fp32|fp64`, `--warmup N`, `--repeat N`, `--threads N`, `--sort-algo auto|radix|radix4|bitonic`, and `--json FILE`.
- Reports upload, compute (host & GPU timestamp), readback, `phase-gap`, active/cached/staging/peak memory bytes, submissions, dispatches, barriers, selected variant, and feature exclusion reasons. Public Math function benchmark coverage is tracked in `benchmarks/math_api_coverage.csv`.

### Domain-Specific Benchmarks (`benchmarks/BUILD.bazel` & `benchmarks/embed/BUILD.bazel`)

| Bazel Target | Measured Subsystem & Options |
| --- | --- |
| `//benchmarks:event_benchmark` | Event emit/enqueue/dispatch throughput, timer & `sulfur_runtime` tick overhead |
| `//benchmarks:svg_benchmark` | SVG XML parse, CSS resolution, path prep, Vulkan draw/submit/wait, texture creation, readback (`--trace` for short API trace) |
| `//benchmarks:ui_benchmark` | Control creation, preferred-size measurement, hit testing, input dispatch, and `--render` offscreen drawing at `10..10,000` controls |
| `//benchmarks:ui_benchmark -- --collections` | List and tree operations, offscreen Vulkan rendering, memory and visible row counts at 1,000, 10,000 and 100,000 records |
| `//benchmarks:mesh_benchmark` | CPU `sulfur_mesh_build` deduplication, welding, normal generation, peak & retained bytes |
| `//benchmarks:obj_benchmark` | OBJ/MTL parse, triangulation, dedup, image decode, GPU upload, traditional & PBR multi-light frame times |
| `//benchmarks:fbx_benchmark` | FBX import/bake, CPU vs Vulkan deformation at `256 / 8,192 / 131,072` vertices, `--shared-occurrences` (`100..100,000` occurrences) |
| `//benchmarks:lighting_bench` | IBL compute preprocessing, area-light sampling (`4..256` samples), `--scene` shared materials/scoped lights, `--large-world` (`10^12` FP64 offset) |
| `//benchmarks:shadow_benchmark` | Shadow atlas packing, depth caster passes, masked material sampling, `WHEN_INVALIDATED` cache hits |
| `//benchmarks/embed:embedding` | CPython 3.15 vs QuickJS context startup, call overhead, native binding calls, and typed buffer throughput |
