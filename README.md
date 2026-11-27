# Sulfur

Sulfur is a general-purpose, high-performance application development framework written in C. It is designed to provide an integrated foundation for computation, scientific modeling, physics, graphics, windowing, user interfaces, and native system interaction.

Sulfur uses Vulkan as its primary GPU execution foundation while supporting native CPU execution and operating system functionality. It is not limited to a graphics framework, game engine, mathematical library, or Vulkan wrapper.

## Capabilities

Sulfur is intended to support:

- Parallel and general-purpose computation
- Mathematical and numerical operations
- Scientific and physics simulation
- Vulkan graphics and visualization
- Native and offscreen rendering
- Window creation and presentation
- Keyboard, pointer, touch, and controller input
- General-purpose desktop user interfaces
- CPU and GPU resource discovery and utilization

Capabilities are independent. A command-line numerical application should not require windowing or graphics initialization, and an offscreen graphics application should not require a window or UI.

## Architectural Direction

- Computation is a fundamental capability, independent of graphics.
- Graphics, windowing, input, and UI are independent subsystems.
- Native CPU execution and Vulkan execution may coexist.
- GPU acceleration is not assumed to be preferable for every workload.
- Unnecessary CPU/GPU data transfers and unused subsystem initialization should be avoided.
- Platform-specific functionality should remain isolated.
- Public APIs should provide access to native functionality where appropriate.
- Framework dependencies should reflect actual functional requirements, not subsystem membership.

Sulfur does not establish a central application object, mandatory event loop, game-engine entity model, or application-specific execution architecture during initialization.

## Project Layout

```text
include/sulfur/    Public Sulfur headers
src/device/       Vulkan device discovery and logical devices
src/core/          Framework infrastructure
src/system/        Operating system and hardware integration
src/memory/        Vulkan buffer allocation, mapping and transfers
src/compute/       Vulkan computational programs and execution
src/scheduler/     Adaptive partitioning across computational devices
src/math/          Mathematical and numerical computation
src/physics/       Physics and scientific simulation
src/graphics/      Vulkan graphics and visualization
src/window/        Native window and presentation support
src/input/         Input discovery and event handling
src/ui/            General-purpose user interface support
src/internal/      Private implementation definitions
tests/unit/        Isolated unit tests
tests/integration/ Cross-subsystem integration tests
examples/          Independent supported examples
sandbox/           Experimental and exploratory applications
benchmarks/        Performance benchmarks
docs/              Documentation
external/vulkan/   Project-local Vulkan SDK components
third_party/cmocka/ Native Bazel cmocka build metadata
```

The source directories define organizational boundaries, not mandatory implementation dependencies.

## Technology

- C23
- Bazel 9.3.3
- Bzlmod
- `rules_cc`
- Clang by default; GCC remains supported
- Vulkan 1.4 SDK tooling
- cmocka

The primary target is `//:sulfur`. Public headers live under `include/sulfur/`, and public symbols use the `sulfur_` prefix.
The Bazel toolchain selects Clang through `.bazelrc`. To build with GCC instead, pass `--repo_env=CC=gcc` to Bazel.

## Building

Install the Vulkan SDK 1.4.363.1 for Linux x86_64 at `external/vulkan/1.4.363.1/x86_64` before building. The SDK binaries are kept out of Git; `external/vulkan/BUILD.bazel` supplies their Bazel targets.

```bash
bazel build //...
bazel build --config=debug //...
bazel build --config=release //...
bazel build --config=asan //...
bazel build --config=tsan //...
bazel clean
```

## Testing

```bash
bazel test //...
bazel test --config=debug //...
bazel test --config=asan //...
bazel test --config=tsan //...
```

Unit tests use cmocka and must not require physical Vulkan hardware. Integration tests may require a local Vulkan implementation and should be run with current hardware discovery enabled.

## Examples

```bash
bazel run //examples/device:discovery
bazel run //examples/memory:buffer
bazel run //examples/compute:rotation
bazel run //examples/scheduler:rotation
bazel run //examples/math:arithmetic
bazel run //examples/math:vectors
bazel run //examples/math:matrices
bazel run //examples/math:quaternions
bazel run //examples/math:transforms
bazel run //examples/math:reductions
bazel run //examples/math:benchmark
```

All examples depend only on Sulfur's public API.

## Device Discovery

The first implemented capability is hardware-independent Vulkan device discovery.

Public API:

```c
sulfur_status sulfur_device_init(sulfur_device_context **context);
sulfur_status sulfur_device_count(const sulfur_device_context *context, size_t *count);
sulfur_status sulfur_device_get(const sulfur_device_context *context, size_t index,
                                sulfur_device_info *info);
void sulfur_device_destroy(sulfur_device_context *context);
```

The API reports device identity, memory heaps and types, queue families, computational capabilities, specialized hardware properties (`subgroup_size`, `subgroup_size_control`, `VK_KHR_cooperative_matrix` shapes/component types/scopes, `VK_KHR_ray_query`/`VK_KHR_acceleration_structure`/`VK_KHR_buffer_device_address`, and `VK_KHR_shader_integer_dot_product`), and device limits, explicitly distinguishing extension availability, supported features, and enabled logical device features. Vulkan types and state remain internal. Device information is valid for the lifetime of the owning discovery context.

Discovery itself does not create logical devices, acquire queues or require presentation surfaces. CPU, integrated GPU, discrete GPU, virtual GPU and other Vulkan implementations are eligible for discovery.

Run the discovery example with:

```bash
bazel run //examples/device:discovery
```

## Logical Devices and Buffers

Open a discovered device with `sulfur_device_open(context, index, requested_features, &device)`. A null feature request enables only the built-in capabilities needed for memory transfers. Requested optional features must be available or opening returns `SULFUR_STATUS_UNSUPPORTED`. `sulfur_device_enabled_features` reports the enabled set separately from the discovered capabilities. Opening requires a transfer-capable queue, with a compute-capable queue preferred; graphics and presentation are not required. Multiple logical devices can be open at once.

Create a buffer with `sulfur_buffer_create(device, &description, &buffer)`. `description.usage` specifies one or more of storage, uniform, transfer source, transfer destination, vertex, index and indirect use. The implementation enables transfer access internally for reads, writes and copies regardless of the declared usage. `description.preference` selects automatic, host, device, shared, upload or readback placement. Host, shared, upload and readback require host-visible memory. Device and automatic prefer device-local memory. `description.required` specifies mandatory device-local, host-visible, coherent or cached properties; `description.preferred` only affects selection. A request with no compatible memory type returns `SULFUR_STATUS_UNSUPPORTED`. Device-local does not necessarily mean dedicated GPU memory, and shared placement does not make unsynchronized simultaneous host and device access safe.

`sulfur_buffer_get_info` returns the requested size, actual allocation size, usage, actual memory properties and owning logical device. `sulfur_device_memory_stats` reports active buffers and allocations, current and peak bytes allocated by Sulfur, transfer totals, and per-heap budget and usage where supported. The allocation totals include temporary staging allocations while they exist; they are not total system GPU consumption. Vulkan memory budgets are advisory and can change before an allocation.

```c
uint32_t values[4] = {1, 2, 3, 4};
uint32_t output[4] = {0};
sulfur_buffer_desc description = {
    .size = sizeof(values),
    .usage = SULFUR_BUFFER_STORAGE,
    .preference = SULFUR_MEMORY_DEVICE,
};
sulfur_buffer *buffer = NULL;
sulfur_status status = sulfur_buffer_create(device, &description, &buffer);
if (status == SULFUR_STATUS_SUCCESS) {
    status = sulfur_buffer_write(buffer, 0, values, sizeof(values));
}
if (status == SULFUR_STATUS_SUCCESS) {
    status = sulfur_buffer_read(buffer, 0, output, sizeof(output));
}
sulfur_buffer_destroy(buffer);
```

`sulfur_buffer_write`, `sulfur_buffer_read` and `sulfur_buffer_copy` take byte offsets and a nonzero byte length. They validate ranges without overflowing. A successful call has completed its transfer before returning. Host-visible buffers use mapping; other buffers use bounded staging transfers. Cross-device copies use bounded host memory and synchronize both devices. Same-buffer copies with overlapping ranges are rejected. These calls are synchronous, and they do not synchronize external compute work; a future compute caller must complete its writes before transferring and establish the required dependency before device reads.

`sulfur_buffer_map` maps a host-visible range for read, write or read-write access. The pointer is valid only until `sulfur_buffer_unmap`, which flushes noncoherent writes. Mapping for reading invalidates noncoherent data. Only one mapping per buffer is allowed, and buffer reads, writes and copies are rejected while mapped. The caller must avoid concurrent host and device access to mapped memory, even when it is host-coherent. Explicitly unmap before destroying a buffer if the unmap result matters.

The caller owns each buffer and must destroy it before closing its logical device. `sulfur_device_close` returns `SULFUR_STATUS_RESOURCE_BUSY` while buffers remain. The discovery context may be destroyed after opening devices; its Vulkan instance remains alive until the last logical device closes. Do not use the discovery context again after destroying it. Calls that mutate a discovery context or a given logical device, its queue, command pool or buffers must be serialized by the caller; independent logical devices may be used concurrently. Null pointers, invalid ranges, unsupported properties, allocation failures, transfer failures and device loss return `sulfur_status` values where the API has a return value. Stale or fabricated non-null handles cannot be validated.

Run the memory example with:

```bash
bazel run //examples/memory:buffer
```

## Compute Execution

The public [compute API](include/sulfur/compute.h) accepts SPIR-V bytes in memory. A program description names a `GLCompute` entry point, declares its local workgroup dimensions, descriptor bindings, push constant size, shared memory use and required device features. Sulfur validates the SPIR-V header, instruction boundaries, entry point and declared static `LocalSize` before passing the module to Vulkan. Programs using specialization-constant `LocalSizeId` are not supported. Applications must declare metadata that matches their shader; Sulfur does not perform general SPIR-V reflection or compile shader source at runtime.

Prepare a program for each chosen logical device with `sulfur_compute_prepare`. Each prepared pipeline maintains a growable reusable descriptor pool and set array so multiple dependent dispatches in a single batch can reuse the same pipeline with distinct bindings without clobbering previously recorded dispatches. The logical device retains reusable command buffer, fence, and dynamically sized timestamp query pool resources. Storage and uniform bindings accept Sulfur buffers with byte offsets and ranges. The library checks ownership, usage, ranges, alignment and device limits. It also checks requested features against the logical device's **enabled** features. A program can be prepared on multiple devices, but pipelines, descriptors and buffers belong to their individual devices.

`sulfur_compute_submit_batch` and `sulfur_compute_execute_batch` record multiple dependent compute stages (potentially across different pipelines, bindings, push constants, and workgroup dimensions) into a single Vulkan command buffer and queue submission, emitting explicit compute memory barriers for declared RAW, WAR, and WAW dependencies and optional per-stage GPU timestamp measurements (`measure_stages`). `sulfur_compute_submit` and `sulfur_compute_execute` share this execution infrastructure for single-stage dispatches. `sulfur_compute_wait` waits on an operation's fence and reports host submission-to-wait time plus total and optional per-stage device timestamp time when supported. Its timing also reports validation, resource preparation, command recording, submission time, stage count, and barrier count. `sulfur_compute_execution_destroy` waits if needed and releases the handle; reusable resources remain with the pipeline or logical device until their owners are destroyed. A waited handle remains valid while a later dispatch reuses internal resources. The shader must handle invocations outside its application-level element count. Sulfur does not select devices or split workgroups.

`sulfur_compute_device_stats` reports cumulative descriptor, command buffer, fence, query pool, and submission creation or reuse counts for a logical device. These counters include all pipelines prepared on that device and reset when the logical device is closed.
`sulfur_compute_timing` separates resource acquisition, descriptor updates, command recording, queue submission, fence waiting, timestamp retrieval, and synchronous handle cleanup. The phase values are diagnostic subsets; `complete_host_seconds` is the whole synchronous call.

Pending execution keeps its bound buffers alive. A buffer destroy during a pending execution is deferred until completion; that pointer becomes invalid immediately for the caller. Pipeline and program destruction return `SULFUR_STATUS_RESOURCE_BUSY` while dependent objects exist. Buffer reads, writes, mapping and copies on a device with pending compute work return `SULFUR_STATUS_RESOURCE_BUSY`. A successful wait makes shader writes available to subsequent Sulfur memory reads and dependent compute submissions. Calls that mutate a logical device, its command pool or queue must be serialized by the caller. Separate logical devices can submit work concurrently. Program preparation and destruction must also be serialized by the caller. The compute API returns status values for malformed programs, unsupported features, invalid bindings or dispatch sizes, allocation and pipeline failures, submission failures and device loss.

The [rotation example](examples/compute/rotation.c) uses row-major 3 × 3 matrices stored as nine tightly packed FP32 or FP64 scalars. It computes `R × M` for each independent matrix, keeping intermediate values within one shader invocation. It accepts `--matrices`, `--iterations`, `--precision fp32|fp64`, `--axis X|Y|Z`, `--angle` in radians, `--device` as a discovered index and `--repeat`. Defaults are 262144 matrices, 1024 rotations per matrix, FP32, Z axis, 0.01 radians and one measured repetition. When two compatible devices are available, the example also runs equal and throughput-weighted partitions with both devices submitted before either is waited on. It reports upload, host execution, device timestamp where available, readback and end-to-end times separately; repeated runs report medians. A sampled native C reference verifies finite results with an absolute tolerance of `2e-4 + iterations × 5e-7` and relative tolerance `1e-4` for FP32, or `1e-10 + iterations × 1e-12` and `1e-9` for FP64.

Bazel compiles `examples/compute/rotation.comp` to FP32 and FP64 SPIR-V with the project-local SDK's `glslc`, validates each binary with `spirv-val`, and embeds generated C byte arrays in the executable. Changing the shader rebuilds those outputs. No shader file or compiler is needed at runtime. The SDK tools are exposed to Bazel through a local repository in `MODULE.bazel` because the SDK resides under the workspace's `external/` directory.

Build first, then run the resulting executable:

```bash
bazel build --config=release //examples/compute:rotation
./bazel-bin/examples/compute/rotation --matrices 262144 --iterations 1024 --precision fp32 --repeat 3
./bazel-bin/examples/compute/rotation --matrices 262144 --iterations 1024 --precision fp64 --repeat 3
```

Use `bazel run --config=release //examples/compute:rotation -- <options>` when you want Bazel to build and run it in one command. The release configuration is recommended for performance comparisons.

## Adaptive Scheduler

The [scheduler API](include/sulfur/scheduler.h) executes independently partitionable, host-resident workloads across compatible Vulkan compute devices. Create one `sulfur_scheduler` and reuse it across executions. A workload supplies a compute program, a 64-bit logical element count, binding descriptions, and a partition callback. Each binding describes either a per-element host input/output range or a read-only shared input. The callback receives a contiguous logical offset and count and fills the program's push constants and three dispatch dimensions. The shader must limit accesses to that partition and produce the same result as processing the corresponding range in the full workload. Sequential dependencies between partitions are unsupported.

`sulfur_scheduler_execute` is synchronous and returns a result with per-device allocation, partition, transfer and timing diagnostics. The caller owns the host data and program and must keep them alive until execution finishes. Destroy the result with `sulfur_scheduler_result_destroy`, then destroy the scheduler before destroying a program it has used. A scheduler and its program must not be used concurrently by multiple host threads. On failure, output ranges from completed partitions remain written; other ranges are unspecified. Callbacks must be safe to invoke concurrently and must not have externally visible side effects because a failed partition may be incomplete. FP32 and FP64 results may differ slightly across devices and dispatch sizes.

The scheduler discovers devices once, retains logical devices and pipelines, and reuses bounded partition and staging buffers. One active and one alternate compatible buffer collection can be retained per device; staging remains available when the computational layout changes. Idle alternate collections are evicted on allocation pressure or when a third incompatible layout replaces them. The scheduler checks reported memory budgets before retaining an alternate collection. It respects workgroup, buffer binding and available memory limits; allocation failure reduces a device's partition capacity. For unfamiliar large workloads, devices complete useful exploratory partitions before receiving larger assignments. Subsequent assignments use separate estimates for upload, device computation, host submission overhead and readback. Compatible repeated workloads reuse their measured profiles, pipelines and buffers; `profile_key` should represent execution-relevant parameters such as iteration count and precision. Concurrent device workers are created when needed, remain idle on condition variables between calls, and are joined when the scheduler is destroyed. A single participating device executes on the calling thread. The current implementation supports 1D independent ranges and host-resident data; it does not manage arbitrary device-resident data or dependent workloads. Memory transfers remain synchronous per device, while separate devices can progress concurrently.

The [scheduler rotation example](examples/scheduler/rotation.c) uses the same generated shaders as the explicit-device compute example. It accepts `--matrices`, `--iterations`, `--precision fp32|fp64`, `--axis X|Y|Z`, `--angle`, and `--repeat`. It chooses devices and partitions automatically, verifies sampled results against a native C reference, and prints diagnostics for each run. `elapsed_seconds` includes the complete scheduler call; `execution_seconds` isolates worker execution, while `initialization_seconds` and per-device buffer setup expose preparation costs within the total. Repeated executions report the median and range of subsequent elapsed times separately from the first execution.

Build first, then run:

```bash
bazel build --config=release //examples/scheduler:rotation
./bazel-bin/examples/scheduler/rotation --matrices 262144 --iterations 1024 --precision fp32 --repeat 10
./bazel-bin/examples/scheduler/rotation --matrices 262144 --iterations 1024 --precision fp64 --repeat 10
```

## Mathematics Library

The [mathematics API](include/sulfur/math.h) provides hardware-independent mathematical operations across scalar, vector, matrix, quaternion, transform, reduction, physics, computational geometry, statistics, sorting and convolution disciplines:

- `include/sulfur/math/arithmetic.h` — FP32/FP64 and integer scalar utilities and bulk array operations
- `include/sulfur/math/vector.h` — 2D/3D/4D vector algebra and batch operations
- `include/sulfur/math/matrix.h` — fixed 2×2/3×3/4×4 and general row-major matrices, dense multiplication, transpose, inverse, determinant, and linear solvers
- `include/sulfur/math/quaternion.h` — unit quaternion conventions (`{x, y, z, w}`), rotations, SLERP/NLERP, and batch vector rotation
- `include/sulfur/math/transform.h` — right-handed 4×4 affine/projection transforms and batch point/direction transforms
- `include/sulfur/math/reduction.h` — compensated sum, product, min, max, mean, dot product, and composite midpoint numerical integration
- `include/sulfur/math/physics.h` — direct all-pairs gravitational N-body leapfrog integration
- `include/sulfur/math/geometry.h` — Möller-Trumbore ray-triangle intersection, analytical ray-sphere intersection, and exact batched 3D nearest-neighbor search
- `include/sulfur/math/statistics.h` — deterministic 2D random walk ensembles with portable counter-based PRNG
- `include/sulfur/math/sort.h` — global sorting for `u32`, `u64`, `f32`, and `f64` with total IEEE-754 float ordering (`-Inf < negative < -0.0 < +0.0 < positive < +Inf`, `NaN` rejected without modifying input) and per-stage diagnostics via `sulfur_math_last_sort_diagnostics`
- `include/sulfur/math/convolution.h` — normalized Gaussian kernels and 2D separable Gaussian convolution with clamp-to-edge boundaries, halo-aware partitioning, multi-pass safety, and explicit input/output aliasing guarantees (distinct buffers supported directly with no extra single-pass temporary allocation; exact in-place `input == output` supported safely; partial overlap rejected with `SULFUR_STATUS_INVALID_ARGUMENT`)
- `include/sulfur/math/fractal.h` — FP32/FP64 Mandelbrot escape-time evaluation on a configurable numerical grid

Applications pass an optional `sulfur_math_context *` (which lazily initializes the adaptive scheduler only when beneficial) or `NULL` for direct native CPU execution. Small workloads execute natively without GPU setup overhead; larger workloads automatically route through the adaptive scheduler, operation-local device residency, batched dependent execution, and validated SPIR-V shaders:

- **Dependent Execution & Operation-Local Residency**: Multi-step N-body simulation (`gravity`), multi-pass and large-radius separable Gaussian convolution (`convolution`), global parallel GPU radix sort (`sorting`), and dense/tiled matrix multiplication (`matrix`) keep intermediate state resident on device across stages with explicit slot validity tracking (never inferring residency validity from host pointer equality) and record dependent stages into single-submission command batches with device-side memory barriers. Multi-device heterogeneous execution uses measured complete-operation costs and bounded host-staged cross-device region exchange when beneficial, falling back cleanly to bounded-memory partitioning or native execution when device limits are exceeded.
- **Specialized Hardware Acceleration**:
  - **Subgroups (Vulkan 1.1+)**: Reductions, dot products, numerical integration, and parallel GPU radix sort automatically select subgroup-accelerated SPIR-V variants (`subgroupAdd`/`Mul`/`Min`/`Max`, `subgroupExclusiveAdd`) handling arbitrary subgroup sizes and preserving compensated summation, with automatic Vulkan 1.0 shared-memory fallback.
  - **Cooperative Matrices (`VK_KHR_cooperative_matrix`)**: Sulfur discovers all supported `M×N×K` shapes, component types, and scopes. Full-precision `SULFUR_MATH_F32` / `SULFUR_MATH_F64` GEMM never silently substitutes reduced-precision FP16/BF16/INT8 matrix modes; when hardware lacks a compatible full-precision cooperative matrix mode, Sulfur retains full-precision compute GEMM and reports the exclusion reason in diagnostics.
  - **Hardware Ray Queries (`VK_KHR_ray_query`)**: FP32 batch ray-triangle intersection automatically selects between hardware BVH traversal (`VK_KHR_ray_query` + `VK_KHR_acceleration_structure`, preserving all-hits `hit_count` and closest `t, u, v, closest_triangle` in a single BLAS/TLAS build + trace submission) and compute traversal based on measured complete-operation cost. FP64 intersection remains on the double-precision compute shader with explicit diagnostic exclusion reporting.
  - **Extended Diagnostics**: `sulfur_math_diagnostics` reports queue submissions, dispatches, memory barriers, upload/readback/cross-device byte volumes, device residency, selected execution variant, and specialized-feature exclusion reasons.

Remaining limitations: operation-local residency is scoped to a single public math call (transparent cross-call persistence and arbitrary user-defined computational graphs are out of scope); global radix sort executes single-device; Vulkan runtime execution under ThreadSanitizer is unsupported by external GPU drivers (unit tests run cleanly under TSan).

## Computational Benchmark Suite

The standalone [benchmark utility](benchmarks/BUILD.bazel) (`//benchmarks:benchmark`) compares five execution backends across seven computational disciplines without becoming a dependency of `//:sulfur`:

- `native-single` — single-threaded native C23 baseline
- `native-multi` — multithreaded native C23 using a persistent POSIX thread pool scoped to `benchmarks/`
- `raw-vulkan` — standalone Vulkan 1.0 compute runner with no Sulfur dependencies
- `sulfur-compute` — direct Sulfur Device/Memory/Compute execution on the same selected GPU using the exact same SPIR-V binary as `raw-vulkan`
- `sulfur-math` — exclusively Sulfur's public `<sulfur/math.h>` API with automatic hardware and execution-path selection

The registry currently contains 31 benchmarks; `--list` prints their names and size profiles. Each benchmark supports deterministic seeded input generation, `small|medium|large|extreme` size presets, warm-up and repeated measurement, detailed timing breakdowns, numerical verification, a consolidated summary, and optional structured JSON output (`--json`). The summary reports version 1 scores, calculated as `max(1, 1000 - mean milliseconds)` for verified runs, plus scores over the common verified workload set. The public Math function inventory is in [math_api_coverage.csv](benchmarks/math_api_coverage.csv).

Sulfur Compute host timing now includes its full synchronous execution call, matching the raw Vulkan runner's execution boundary. Scheduled Sulfur Math reports active, cached, staging, retained, and peak allocation bytes when available. A missing memory measurement is shown as unavailable. Phase timings may not add up to total latency because host preparation and postprocessing are separate costs and concurrent device phases overlap. Multi-stage operations report their complete public-call time.
The signed `phase-gap` field shows the median total minus the separately reported median upload, compute, and readback phases. A positive value includes host work and other unmeasured costs; a negative value can reflect overlap or differences between independently calculated medians. It is not an additional execution phase.

Build in release mode and run:

```bash
bazel build --config=release //benchmarks:benchmark
./bazel-bin/benchmarks/benchmark --list
./bazel-bin/benchmarks/benchmark --size medium --repeat 5
./bazel-bin/benchmarks/benchmark matrix convolution --size large --precision fp32 --json results.json
./bazel-bin/benchmarks/benchmark sorting --size medium --type u32 --dist uniform
./bazel-bin/benchmarks/benchmark sorting --size large --precision fp64 --sort-algo radix
./bazel-bin/benchmarks/benchmark sorting --size medium --precision fp64 --sort-algo bitonic
./bazel-bin/benchmarks/benchmark ray-sphere --rays 1000000 --spheres 16 --precision fp32
./bazel-bin/benchmarks/benchmark nearest --points 1024 --queries 1024 --precision fp64
./bazel-bin/benchmarks/benchmark reduction --elements 1000000 --reduce-op dot --precision fp32
./bazel-bin/benchmarks/benchmark mandelbrot --width 512 --height 512 --iterations 128 --precision fp64
./bazel-bin/benchmarks/benchmark solar --bodies 100 --steps 365 --precision fp64
./bazel-bin/benchmarks/benchmark array-float --elements 1000000 --precision fp64 --operation lerp --in-place 1
./bazel-bin/benchmarks/benchmark descriptive-float --elements 1000000 --operation product
```

`ray-sphere` reports the nearest nonnegative ray parameter, hit count, and lowest-index closest sphere; it treats a tangent and a ray starting inside a sphere as hits. `nearest` performs exhaustive exact search and returns Euclidean distance and the lowest-index point in a tie. `reduction` benchmarks sum, minimum, maximum, and dot product through `--reduce-op sum|min|max|dot`; its Math backend uses the existing public reduction operations. These workloads use the same embedded SPIR-V for raw Vulkan and explicit Sulfur Compute. Their GPU paths require inputs that fit the selected device's storage-buffer ranges; unsupported configurations are reported as skips.

`mandelbrot` computes escape iteration counts on a half-open complex-plane rectangle. `--min-x`, `--max-x`, `--min-y`, and `--max-y` set its bounds; `--iterations` sets the escape limit. The default rectangle is `[-2, 1) × [-1.5, 1.5)`. Raw Vulkan and Sulfur Compute use the same shader, and Sulfur Math distributes independent output rows automatically when acceleration is beneficial.

`solar` reuses the existing N-body engine for repeated orbital updates in astronomical units, years, and solar masses. It initializes a central star, eight planets at representative orbital radii and masses, and additional low-mass bodies. The benchmark reports trajectory agreement with its native reference plus relative energy and angular-momentum drift. Its GPU backends keep positions and velocities device-resident between dependent time steps.

For `sorting`, `gravity`, and `convolution`, `raw-vulkan` and `sulfur-compute` use single-submission batched command buffers with compute memory barriers between dependent stages so framework overhead is measured separately from batching and specialized hardware acceleration. Use `--sort-algo auto|radix|radix4|bitonic` to select between equivalent 8-bit parallel GPU radix (default for `auto`), 4-bit parallel GPU radix, and GPU bitonic sorting for `raw-vulkan` and `sulfur-compute`, while `sulfur-math` always exercises automatic public `<sulfur/math.h>` selection. Both console and JSON output report extended Sulfur Math diagnostics (submissions, dispatches, barriers, upload/readback/cross-device bytes, residency, selected variant, and exclusion reasons) alongside sorting stage diagnostics, distinguishing `unavailable`/`null` from `0.00ms`.

## Current Status

Bazel is the sole supported build system. Device discovery, logical devices, buffers, transfers, compute execution, the adaptive scheduler (with partial reduction collection and halo-enabled partitioning), the mathematics library, the standalone computational benchmark suite, unit tests, integration tests and all examples are registered as native Bazel targets. Bazel tests rerun instead of reusing cached results, so integration results reflect the current device environment.

Windowing supports native Linux Wayland windows and logical panes. Graphics, input and UI subsystems are not yet implemented. Verification availability depends on the local Vulkan implementation and validation layers.

## Windowing

Link the `//:sulfur_window` Bazel target and include `<sulfur/window.h>`. A window context owns one Wayland connection and can hold multiple independent windows. Create it with `sulfur_window_context_create`, create windows with `sulfur_window_create`, process events with `sulfur_window_poll_events` or `sulfur_window_wait_events`, and destroy each window before destroying the context. Destroying a context also destroys any windows still owned by it. Close requests set `sulfur_window_should_close`; they do not destroy a window or close other windows.

Pass `NULL` as the window configuration for the defaults: title `Sulfur`, 1280 by 720 logical content pixels, resizable, decorated, and initially visible. To override individual values, call `sulfur_window_config_default`, change the desired fields, and pass the resulting structure. Set `decorated` to `false` for a borderless request. Windowing requests server-side decorations through `xdg-decoration` and draws its own title bar and controls when the compositor selects client-side decorations or does not support that protocol. This fallback needs Wayland shared memory and subsurfaces and an installed TrueType sans-serif font. A compositor can override a borderless request; the effective `decorated` state reports its decision. Configuration structures supplied to `sulfur_window_create` must have nonzero width and height. Minimum and maximum dimensions use zero for no constraint; `sulfur_window_set_size_limits` can update them later. Use `sulfur_window_get_requested_info` for requested properties and `sulfur_window_get_info` for compositor-confirmed properties, including effective `decorated` state, logical content size, framebuffer content size, scale, fullscreen, and maximized state. `outer_width` and `outer_height` include client-side decorations, equal the content size for borderless windows, and are zero when the compositor owns decorations because Wayland does not expose its frame size. A visible window initially receives an internal solid-color shared-memory buffer so it appears without Graphics; this is not a public rendering API.

Each window owns a default pane that follows its logical content size. Additional panes are independent rectangles in logical coordinates, relative to the upper-left content corner. Their bounds may overlap or extend beyond the window. New panes with default configuration cover the window's current logical content and receive a stacking order above existing panes. Panes can be moved, resized, reordered, and hidden without changing other panes. The default pane cannot be destroyed separately. Stacking order is metadata for future Graphics consumers; it does not render or clip content.

Run `bazel run //examples/window:native` under Wayland for two decorated windows, overlapping panes, resize observation, and solid backgrounds. Run `bazel run //examples/window:borderless` for an explicit borderless request. The default example uses the private shared-memory helper solely to make the native windows visible. A headless environment cannot run either example. `bazel test //tests/unit:window_test` exercises pane behavior without a compositor; `bazel test //tests/integration:window_test --test_output=all` explicitly prints a skip when no Wayland compositor is available.

Wayland does not support application-controlled absolute desktop positions. The compositor chooses the final window size and may ignore maximize or fullscreen requests. Visibility cannot currently be changed to hidden after creation, and xdg-shell has no general restore request for a minimized window; these calls return `SULFUR_STATUS_UNSUPPORTED`. Minimize is a request without a corresponding compositor-confirmed state, so `minimized` is not reported as true. Input, rendering, Vulkan surfaces, and pane compositing remain outside Windowing.
