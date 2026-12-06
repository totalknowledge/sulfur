# Device, Memory, and Compute

**Headers**: `<sulfur/status.h>`, `<sulfur/device.h>`, `<sulfur/memory.h>`, `<sulfur/compute.h>`
**Bazel Target**: `//:sulfur`

Standalone compute applications require **no** Graphics, Windowing, Surface, Swapchain, Event, or UI initialization.

For an existing mathematical or geometric operation, start with [Math](mathematics.md). For custom SPIR-V, create a program and use `sulfur_compute_prepare(program, &pipeline)` and `sulfur_buffer_create(&desc, &buffer)`. The pipeline is a logical preparation handle. Execution internally selects a compatible device, prepares the device pipeline and manages the bound buffers. These operations do not require Scheduler. Use [Scheduler](scheduler.md) for custom partitionable workloads that need distribution, and the [Math-to-Graphics mesh bridge](graphics.md) for generated geometry.

Use `//:sulfur` or SDK `sulfur-compute`. The discovery and device-inspection APIs below support diagnostics, benchmarking and specialized implementation work.

## 1. Status Codes (`<sulfur/status.h>`)

Every fallible operation returns `sulfur_status` (`SULFUR_STATUS_SUCCESS == 0`). Convert any status to a human-readable message with `const char *sulfur_status_string(sulfur_status status)`.

Key status values:
- `SULFUR_STATUS_INVALID_ARGUMENT`, `SULFUR_STATUS_INVALID_DEVICE_INDEX`, `SULFUR_STATUS_INVALID_RANGE`, `SULFUR_STATUS_INVALID_PROGRAM`
- `SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION`, `SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION`, `SULFUR_STATUS_NO_PHYSICAL_DEVICES`, `SULFUR_STATUS_ENUMERATION_FAILED`, `SULFUR_STATUS_INITIALIZATION_FAILED`
- `SULFUR_STATUS_ALLOCATION_FAILED`, `SULFUR_STATUS_UNSUPPORTED`, `SULFUR_STATUS_RESOURCE_BUSY`
- `SULFUR_STATUS_DEVICE_LOST`, `SULFUR_STATUS_TRANSFER_FAILED`, `SULFUR_STATUS_COMPUTE_FAILED`

## 2. Device diagnostics and explicit discovery (`<sulfur/device.h>`)

### Discovery
```c
sulfur_device_context *ctx = NULL;
sulfur_status st = sulfur_device_init(&ctx);
size_t count = 0;
sulfur_device_count(ctx, &count);
for (size_t i = 0; i < count; ++i) {
    sulfur_device_info info;
    sulfur_device_get(ctx, i, &info);
    /* Inspect info.type, info.capabilities, info.limits, info.specialized */
}
```
- Eligible device types (`sulfur_device_type`): `DISCRETE_GPU`, `INTEGRATED_GPU`, `VIRTUAL_GPU`, `CPU` (e.g., lavapipe/llvmpipe), `OTHER`.
- `sulfur_device_info` reports:
  - Identity: `name`, `driver_name`, `driver_info`, `vendor_id`, `device_id`, `uuid[16]`, `vulkan_api_major/minor/patch`.
  - Memory topology: `total_device_local_memory`, `memory_heaps[]` (including `budget_available`, `budget`, `usage`), `memory_types[]` (`host_visible`, `host_coherent`, `host_cached`, `device_local`).
  - Queue families: `queue_families[]` (`compute`, `graphics`, `transfer`, `sparse_binding`).
  - `sulfur_compute_capabilities`: `integer_{8,16,32,64}`, `float_{16,32,64}`, `storage_buffer_{8,16,integer_64,float_16,float_32,float_64}`, `atomic_storage_{buffer,image}`, `subgroup_{arithmetic,ballot,vote,shuffle,compute}`, `cooperative_matrix`, `ray_query`, `integer_dot_product`.
  - `sulfur_compute_limits`: `max_workgroup_count[3]`, `max_workgroup_size[3]`, `max_workgroup_invocations`, `max_shared_memory_size`, `max_storage_buffer_range`, `max_uniform_buffer_range`, `max_memory_allocation_count`, `min_storage_buffer_offset_alignment`, `min_uniform_buffer_offset_alignment`.
  - `sulfur_specialized_properties`: `subgroup_size`, `min/max_subgroup_size`, `subgroup_size_control`, extension booleans (`has_coop_matrix_ext`, `has_ray_query_ext`, `has_acceleration_structure_ext`, `has_buffer_device_address_ext`, `has_integer_dot_product_ext`, `vulkan_memory_model`), and up to `SULFUR_DEVICE_MAX_COOP_MATRIX_MODES` (`32`) `sulfur_coop_matrix_mode` entries (`m`, `n`, `k`, component types, `subgroup_scope`).

### Logical Devices
- Open with `sulfur_device_open(ctx, index, &requested_features, &device)`. Pass `NULL` for `requested_features` to enable only baseline transfer/compute support. Requesting any unsupported capability returns `SULFUR_STATUS_UNSUPPORTED`.
- Opening requires a transfer-capable queue (preferring a compute+transfer queue) and requires **no** graphics or presentation support.
- **Discovered vs Enabled Features**: `info.capabilities` lists what physical hardware supports; `sulfur_device_enabled_features(device, &enabled)` reports what was actually enabled when opening the logical device. Device-specific pipeline creation validates the shader against enabled features.
- **Lifetime**: `sulfur_device_destroy(ctx)` may be called immediately after opening logical devices (the underlying `VkInstance` is reference-counted until the last `sulfur_device` closes), but `ctx` itself must not be passed to API calls after `sulfur_device_destroy(ctx)`.
- `sulfur_device_close(device)` returns `SULFUR_STATUS_RESOURCE_BUSY` if any buffers, pipelines, or pending compute executions still exist on `device`.

## 3. Memory Allocation, Mapping, and Transfers (`<sulfur/memory.h>`)

### Buffer Creation
```c
#include <sulfur/memory.h>

sulfur_status create_storage_buffer(uint64_t byte_size, sulfur_buffer **buffer)
{
    const sulfur_buffer_desc desc = {
        .size = byte_size,
        .usage = SULFUR_BUFFER_STORAGE,
        .preference = SULFUR_MEMORY_DEVICE,
    };
    return sulfur_buffer_create(&desc, buffer);
}
```
- **Usage flags** (`sulfur_buffer_usage`): `SULFUR_BUFFER_STORAGE`, `UNIFORM`, `TRANSFER_SOURCE`, `TRANSFER_DESTINATION`, `VERTEX`, `INDEX`, `INDIRECT`. Sulfur internally adds Vulkan transfer flags so `sulfur_buffer_read/write/copy` work regardless of declared usage.
- **Placement preferences** (`sulfur_memory_preference`):
  - `SULFUR_MEMORY_AUTOMATIC`, `SULFUR_MEMORY_DEVICE` — prefer `device_local`.
  - `SULFUR_MEMORY_HOST`, `SULFUR_MEMORY_SHARED`, `SULFUR_MEMORY_UPLOAD`, `SULFUR_MEMORY_READBACK` — require `host_visible` (`READBACK` prefers `host_cached`, `SHARED` prefers `device_local + host_visible`).
- `desc.required` enforces mandatory `sulfur_memory_properties` (`SULFUR_STATUS_UNSUPPORTED` if unsatisfiable); `desc.preferred` guides tie-breaking.
- Inspect actual allocation properties via `sulfur_buffer_get_info(buf, &info)` and device-wide totals/heap budgets via `sulfur_device_memory_stats(device, &stats)`.

### Mapping and Synchronous Transfers
- `sulfur_buffer_write(buf, offset, data, size)` / `sulfur_buffer_read(buf, offset, data, size)` / `sulfur_buffer_copy(src, src_off, dst, dst_off, size)`:
  - `size` must be `> 0` and overflow-safe within buffer bounds.
  - Synchronous: transfers are complete upon `SULFUR_STATUS_SUCCESS`.
  - Host-visible buffers transfer via mapping; non-host-visible buffers use bounded staging buffers; cross-device copies stage through bounded host memory and synchronize both devices.
  - Overlapping same-buffer copies are rejected (`SULFUR_STATUS_INVALID_ARGUMENT`).
- `sulfur_buffer_map(buf, offset, size, SULFUR_MAP_{READ,WRITE,READ_WRITE}, &ptr)` / `sulfur_buffer_unmap(buf)`:
  - Requires `host_visible` memory (`SULFUR_STATUS_UNSUPPORTED` otherwise).
  - Automatically invalidates non-coherent ranges on `READ`/`READ_WRITE` map and flushes on `WRITE`/`READ_WRITE` unmap (aligned to `nonCoherentAtomSize`).
  - Only one active mapping per buffer is allowed. While mapped, `read`, `write`, and `copy` return `SULFUR_STATUS_RESOURCE_BUSY`.
  - If compute work is pending on `device`, `read`, `write`, `copy`, and `map` return `SULFUR_STATUS_RESOURCE_BUSY`.

## 4. SPIR-V Compute Programs, Pipelines, and Execution (`<sulfur/compute.h>`)

### Program Creation and Validation
Sulfur accepts precompiled SPIR-V words in memory (compiled at build time via `@vulkan_sdk_tools//:bin/glslc` and validated with `spirv-val`). Sulfur **does not** compile GLSL at runtime or perform general SPIR-V reflection:
- `sulfur_compute_program_desc` must explicitly declare `spirv`, `spirv_size`, `entry_point`, `bindings[]` (`SULFUR_COMPUTE_STORAGE_BUFFER` or `SULFUR_COMPUTE_UNIFORM_BUFFER`, plus `SULFUR_COMPUTE_{READ,WRITE,READ_WRITE}`), `push_constant_size`, static `local_size[3]`, `shared_memory_bytes`, and `required_features`.
- Sulfur validates the SPIR-V header, word alignment, instruction bounds, `GLCompute` entry point, and static `OpExecutionMode ... LocalSize`. Specialization-constant `LocalSizeId` is **unsupported** (`SULFUR_STATUS_INVALID_PROGRAM`).
- Shaders must guard out-of-bounds global invocation IDs when element counts are not exact multiples of `local_size`.

### Pipeline preparation

`sulfur_compute_prepare(program, &pipeline)` borrows the program. Sulfur checks physical limits and shader requirements when preparing the selected device's pipeline for execution. Handle execution errors even when creating the logical pipeline succeeds.

### Single-Stage and Multi-Stage Batched Execution
- **Single stage**:
  - Synchronous: `sulfur_compute_execute(pipeline, &dispatch, &timing)`
  - Asynchronous: `sulfur_compute_submit(pipeline, &dispatch, &exec)` -> `sulfur_compute_wait(exec, &timing)` -> `sulfur_compute_execution_destroy(exec)`
- **Dependent multi-stage batch (`sulfur_compute_batch`)**:
  - Records multiple `sulfur_compute_stage` items (potentially across different pipelines on the **same** logical device) into one command buffer and one queue submission!
  - `stage.dependencies` bitmask (`SULFUR_COMPUTE_DEPENDENCY_READ_AFTER_WRITE`, `WRITE_AFTER_READ`, `WRITE_AFTER_WRITE`, `ALL`) inserts explicit compute-to-compute `VkMemoryBarrier`s between stages.
  - Set `batch.measure_stages = true` to record GPU timestamps per stage:
    - Synchronous `sulfur_compute_execute_batch(&batch, &timing)` fills caller-supplied `batch.stage_device_seconds[0..stage_count-1]`.
    - Asynchronous `sulfur_compute_submit_batch(&batch, &exec)` ignores `batch.stage_device_seconds`; retrieve stage times after `sulfur_compute_wait` via `sulfur_compute_execution_stage_times(exec, array, capacity, &count)`.
- **Diagnostics**:
  - `sulfur_compute_timing` distinguishes `complete_host_seconds` (full `execute` call including cleanup; `0` for `submit`/`wait`), `host_seconds` (submit-to-fence), `device_seconds` (GPU timestamps when `device_time_available`), `preparation_seconds`, `resource_acquisition_seconds`, `descriptor_seconds`, `command_recording_seconds`, `queue_submission_seconds`, `fence_wait_seconds`, `timestamp_read_seconds`, `cleanup_seconds`, `stage_count`, and `barrier_count`.
  - `sulfur_compute_device_stats(device, &stats)` reports cumulative allocations vs reuses of descriptor sets, command buffers, fences, and query pools.

### Synchronization, Threading, and Lifetime Rules
- Keep bound resources alive through asynchronous work. Handle `SULFUR_STATUS_RESOURCE_BUSY` when an operation conflicts with pending work. Use Scheduler when the workload calls for distribution across multiple devices.
- Calling `sulfur_buffer_destroy(buf)` while `buf` is bound to an in-flight `sulfur_compute_execution` marks `destroy_pending = true`: the caller's pointer becomes immediately invalid and the Vulkan buffer is freed automatically when execution completes.
- `sulfur_compute_pipeline_destroy` and `sulfur_compute_program_destroy` return `SULFUR_STATUS_RESOURCE_BUSY` if executions or child pipelines still exist.
- Serialize competing host mutations of the same program and manage the lifetime of its pipelines and executions.

## 5. Native Vulkan Interoperability Boundaries

- **`device.h`, `memory.h`, and `compute.h` keep `VkInstance`, `VkDevice`, and `VkBuffer` opaque.** Do not include `src/device/device_internal.h` or `src/memory/memory_internal.h` in application code (their Bazel headers are internal).
- Public native Vulkan handle interop is provided on the **Graphics** side (`<sulfur/graphics.h>`):
  - `sulfur_graphics_get_device(gfx, &borrowed_sulfur_device)` reports the Graphics context's borrowed device for inspection and specialized interop. It is not a parameter to generic Memory or Compute preparation.
  - `sulfur_graphics_get_native(gfx, &native)` exposes borrowed `VkInstance`, `VkPhysicalDevice`, `VkDevice`, `VkQueue`, and `queue_family`.
  - `sulfur_graphics_geometry_get_native` and `sulfur_graphics_draw_native` interoperate with custom Vulkan pipelines.

## 6. Run a custom shader

1. Create a program from a precompiled shader and declared bindings with `sulfur_compute_program_create`.
2. Prepare the logical pipeline with `sulfur_compute_prepare(program, &pipeline)`.
3. Create resource buffers with `sulfur_buffer_create(&desc, &buffer)`. Upload inputs with `sulfur_buffer_write`.
4. Bind buffers and submit `sulfur_compute_execute` or `sulfur_compute_execute_batch`. For asynchronous execution, use submit and wait, then destroy the execution.
5. Use `sulfur_buffer_read` only when CPU output is needed. Destroy buffers and pipelines before their owning dependencies, including the program.

See the automatic path in [Compute rotation](../../../../examples/compute/rotation.c), [Memory buffer operations](../../../../examples/memory/buffer.c), and [Compute integration tests](../../../../tests/integration/compute_test.c). The explicit device implementations are internal. Use public discovery and statistics when diagnosing device behavior.
