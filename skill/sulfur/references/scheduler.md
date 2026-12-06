# Adaptive Scheduler

**Header**: `<sulfur/scheduler.h>` (includes `<sulfur/compute.h>`)
**Build** — `//:sulfur` or SDK `sulfur-compute`. Native Scheduler uses `//:sulfur_scheduler_native` or `sulfur-core`.

`sulfur_scheduler` partitions 1D, host-resident, data-parallel SPIR-V workloads across one or more compatible Vulkan compute devices, retaining logical devices, pipelines, partition/staging buffers, and measured throughput profiles across repeated calls.

## 1. Lifecycle and Ownership

```c
sulfur_scheduler *scheduler = NULL;
sulfur_status st = sulfur_scheduler_create(&scheduler);

sulfur_scheduler_result result = {0};
st = sulfur_scheduler_execute(scheduler, &workload, &result);
/* Inspect result and result.devices[0..result.device_result_count - 1] */
sulfur_scheduler_result_destroy(&result);

sulfur_scheduler_destroy(scheduler);
/* Only destroy sulfur_compute_program AFTER destroying any scheduler that used it! */
```

- **Device Discovery**: `sulfur_scheduler_create` discovers devices once and lazily opens/retains compatible logical devices and pipelines.
- **Destruction Order**: Destroy `result` with `sulfur_scheduler_result_destroy(&result)` (frees `result.devices`). Always call `sulfur_scheduler_destroy(scheduler)` **before** calling `sulfur_compute_program_destroy(program)` on any program used by that scheduler, because the scheduler caches prepared `sulfur_compute_pipeline` handles tied to `program`!
- **Thread Ownership**: A `sulfur_scheduler` and its `sulfur_compute_program` must **not** be called concurrently from multiple application threads. Internally, when 2+ devices participate, the scheduler manages its own persistent condition-variable worker threads (joined on `sulfur_scheduler_destroy`); when 1 device participates, it executes directly on the calling thread.

## 2. Workload, Binding, Halo, and Partial-Reduction Contracts

### `sulfur_scheduler_workload`
- `program` — `sulfur_compute_program *` (borrowed; must outlive scheduler or until evicted/scheduler destroyed).
- `element_count` — 64-bit logical element count (`> 0`).
- `bindings` / `binding_count` — `const sulfur_scheduler_binding *` describing host memory mappings.
- `partition` / `user` — `sulfur_scheduler_partition_fn` invoked per partition `(user, first, count, push_constants, push_constant_size, workgroups)`.
  - Must be **thread-safe** and **side-effect-free** (concurrent device workers invoke it simultaneously, and failed exploratory partitions may be retried on another device).
  - Must populate `push_constants` and `workgroups[3]` so the shader processes only `[first, first + count)` (shifted to local partition buffer indices when per-element bindings are sliced).
- `profile_key` — Application-chosen `uint64_t` encoding execution-relevant parameters (e.g., iteration count, precision, filter radius) so distinct cost regimes do not pollute each other's throughput profiles.

### `sulfur_scheduler_binding` Modes
Each binding maps a shader descriptor `binding` index to one of four host data patterns:

1. **Per-element input and/or output** (`bytes_per_element > 0`, `shared_bytes == 0`, `partial_bytes == 0`):
   - `input != NULL`: uploads `[first * bytes_per_element, (first + count) * bytes_per_element)` into the partition buffer.
   - `output != NULL`: reads `[0, count * bytes_per_element)` back into `(uint8_t *)output + first * bytes_per_element`.
   - `halo_elements > 0` (read-only input with `output == NULL`): expands the uploaded input window by up to `halo_elements` elements on both sides of `[first, first + count)` (clamped to `[0, element_count)`), enabling stencil/convolution partitioning without device-to-device halo exchange.
2. **Shared read-only broadcast input** (`shared_bytes > 0`, `input != NULL`, `output == NULL`, `bytes_per_element == 0`):
   - Uploads the entire `[0, shared_bytes)` buffer to every participating device (e.g., lookup tables, filter weights, or all-pairs source arrays).
3. **Partial reduction output** (`partial_bytes > 0`, `collect != NULL`, `bytes_per_element == 0`):
   - Allocates `partial_bytes` on the device per partition, reads it into host scratch after completion, and invokes `sulfur_scheduler_collect_fn(user, first, count, data, partial_bytes)` so the host combines per-partition partial reductions deterministically.

Sequential dependencies between partitions in a single `sulfur_scheduler_execute` call are **unsupported**. On error, completed partitions may already have written their slices of `output`; uncompleted ranges are unspecified.

## 3. Adaptive Profiling and Buffer Retention

- **Exploratory vs Profiled Execution**: On unfamiliar large workloads, compatible devices first execute bounded exploratory partitions to measure separate fixed and per-element costs for upload, device compute, submission overhead, and readback. Subsequent partitions and warm calls reuse internal profiles and history, automatically reverting share shifts if regression streaks occur.
- **Buffer Caching & Eviction**: Each device retains one active buffer set plus one alternate cached compatible buffer set, plus upload/readback staging buffers. Before retaining an alternate set, the scheduler checks reported Vulkan heap budgets; allocation pressure or a third incompatible layout evicts idle cached sets.
- **Diagnostics (`sulfur_scheduler_result`)**:
  - Aggregate: `total_elements`, `completed_elements`, `partitions`, `discovered_devices`, `eligible_devices`, `participating_devices`, `elapsed_seconds` (full call), `execution_seconds` (worker interval), `initialization_seconds`, `elements_per_second`, `failed_partitions`, `worker_creations`.
  - Per-device (`result.devices[i]`): `discovered_index`, `name`, `eligible`, `participated`, `exclusion_reason`, `assigned_elements`, `completed_elements`, `partitions`, `min_partition`, `max_partition`, `upload_seconds`, `compute_host_seconds`, `compute_device_seconds`, `readback_seconds`, `buffer_setup_seconds`, `buffer_allocations`, `buffer_reuses`, `estimated_elements_per_second`, `observed_elements_per_second`, `peak_allocated_bytes`, `retained_allocated_bytes`, `active_buffer_bytes`, `cached_buffer_bytes`, `staging_bytes`.

## 4. When to Prefer Direct Compute or Native CPU Over `sulfur_scheduler`

Use Scheduler for custom partitionable host workloads. For existing Math operations or resident pipelines choose the matching high-level Math or direct Compute API.

- **Prefer native CPU (`//:sulfur_math_native` or `context == NULL`)** when:
  - Element counts are small or arithmetic intensity per byte is low (PCIe upload + readback exceeds SIMD/CPU execution time—for example, 1M FP64 Cartesian affine point transforms took ~1.89 ms on 4 CPU threads vs ~5.42 ms across 2 Vulkan devices due to 48 MiB transfer overhead).
  - Control flow is irregular, pointer-chasing, or parsing/triangulation-heavy (such as OBJ/FBX mesh deduplication).
- **Prefer direct `sulfur_compute_*` (`<sulfur/compute.h>`)** when:
  - Data must stay **device-resident** across multiple application frames or custom multi-stage pipelines without host round-trips (`sulfur_scheduler_execute` always reads from and writes back to host memory).
  - Stages have sequential/global barriers across the entire domain (`sulfur_compute_execute_batch` / `sulfur_compute_submit_batch` records dependent stages with explicit `SULFUR_COMPUTE_DEPENDENCY_*` barriers in one submission).
- **Prefer `<sulfur/math.h>` with a `sulfur_math_context *`** when the operation already exists in Sulfur Math: Sulfur Math internally combines native multithreading, single-submission resident batches, and `sulfur_scheduler` using calibrated cost models.

See `examples/scheduler/rotation.c` and `examples/compute/rotation.c`.

## 5. Native CPU execution

Use `<sulfur/scheduler_native.h>` and `//:sulfur_scheduler_native` for
`sulfur_scheduler_run_native`. It runs a caller-provided callback on
half-open ranges and passes a worker index for each range. Use the
returned worker count when collecting per-worker partial results.
The shared pool selects a serial or parallel path from the work estimate.
