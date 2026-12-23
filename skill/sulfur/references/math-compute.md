# Math, Geometry, Physics, and Compute

Always start with `<sulfur/math.h>` (`//:sulfur_math_native` or `//:sulfur`) before dropping to custom SPIR-V compute kernels. Sulfur Math owns scalar, vector, matrix, quaternion, transform, coordinate, geometry, primitive, NURBS, signal, statistics, sorting, compaction, hashing, and simulation algorithms, automatically coordinating native CPU worker pools and multi-device Vulkan execution.

## Targets, Packages, and Headers

| Capability | Bazel Target | SDK Package | Public Headers |
| --- | --- | --- | --- |
| Native CPU Math (no Vulkan/pthreads, `-lm` only) | `//:sulfur_math_native` (`//:sulfur_math_core` + `//:sulfur_math_geometry`) | `sulfur-math` | `<sulfur/math.h>` (context-free APIs), `<sulfur/math/{types,arithmetic,vector,matrix,quaternion,transform,coordinate,geometry,hash,spherical_harmonics}.h>` |
| Scheduled Math + Device/Memory/Compute/Scheduler | `//:sulfur` | `sulfur-compute` | `<sulfur/math.h>`, `<sulfur/math/{reduction,physics,statistics,sort,convolution,fractal,fft,ode,compaction}.h>`, `<sulfur/device.h>`, `<sulfur/memory.h>`, `<sulfur/compute.h>`, `<sulfur/scheduler.h>` |
| Native CPU Worker Pool (no Vulkan) | `//:sulfur_scheduler_native` | `sulfur-core` | `<sulfur/scheduler_native.h>` |
| 2D/3D Rigid-Body Physics | `//:sulfur_physics` | `sulfur-physics` | `<sulfur/physics.h>` |
| Scene-to-Physics Bridge | `//:sulfur_scene_physics` | `sulfur-scene-physics` | `<sulfur/scene_physics.h>` |

- Never link `//:sulfur` when an application only uses `//:sulfur_math_native` symbols.
- Any function taking `sulfur_math_context *` requires `//:sulfur` even when called with `context == NULL`.
- All functions in `reduction.h`, `physics.h`, `statistics.h`, `sort.h`, `convolution.h`, `fractal.h`, `fft.h`, `ode.h`, `compaction.h`, and batch `hash.h` live in `//:sulfur`. Native SHA-256 (`sulfur_sha256_single`, `init`/`update`/`finish`) and `sulfur_ed25519_verify` live in `//:sulfur_math_native`.

Native particle sampling uses `sulfur_sample_shape_f64` and `sulfur_sample_solid_angle_f64` from `<sulfur/math/geometry.h>`. They take caller-provided uniform samples in `[0,1)`. Use a unit axis and the cosine of the half-angle for solid-angle sampling. `sulfur_sample_planar_angle_f64` spreads a direction by an angle within the XY plane. `sulfur_math_hermite_weights_f64` returns the cubic Hermite basis shared by Animation tracks and particle curves. `sulfur_random_uniform_f64` in `<sulfur/math/arithmetic.h>` advances a caller-owned, seedable stream. `sulfur_kinematic_position_f64` in `<sulfur/math/transform.h>` evaluates position under constant acceleration. These functions link with `//:sulfur_math_native` and can run without Graphics or a Vulkan device. See the [Graphics reference](graphics.md#particles-sulfursceneh-sulfur_scene) for Scene emitters and presentation.

## 1. High-Level API: `<sulfur/math.h>`

### Core Conventions and Precision
- **Coordinates & Matrices**: Right-handed 3D (`+X` right, `+Y` up, `+Z` out of screen), row-major storage (`m[r * cols + c]`), column-vector multiplication (`v' = M * v`), angles in radians (right-hand rule).
- **Quaternions**: `{x, y, z, w}` (`w` scalar, identity `{0, 0, 0, 1}`); `q1 * q2` applies `q2` then `q1`.
- **Projections**: `sulfur_transform_perspective_f32` and `sulfur_transform_orthographic_f32` output right-handed Vulkan clip-space matrices (`-Z` forward, depth `[0, 1]`, screen `+Y` downward).
- **Precision (`sulfur_math_type`)**: `SULFUR_MATH_{I32,U32,I64,U64,F32,F64}`. Requested FP32/FP64 precision is never silently downgraded.
- **Aliasing**: Bulk element-wise ops, sorting, FFT, ODE RK4, compaction, LU/Cholesky, Gaussian 2D convolution, FIR, and 2D block DCT allow exact in-place (`out == in`) execution and reject partial overlaps (`SULFUR_STATUS_INVALID_ARGUMENT`).

### Adaptive Execution Context (`sulfur_math_context`)
```c
sulfur_math_context *ctx = NULL;
sulfur_status status = sulfur_math_context_create(&ctx);
/* Pass ctx for adaptive CPU/Vulkan scheduling, or NULL to force native CPU */
status = sulfur_array_add_f64(ctx, a, b, out, count);

sulfur_math_diagnostics diag;
sulfur_math_last_diagnostics(ctx, &diag);
sulfur_math_context_destroy(ctx);
```
- `sulfur_math_context_create` initializes Vulkan/scheduler lazily only when a workload benefits from GPU dispatch.
- Pass `sulfur_math_context_executor(ctx)` (`const sulfur_math_executor *`) to accelerate Audio mixing/graphs/renderers/acoustics (see [audio.md](audio.md)) without coupling Audio directly to Compute.
- Multi-stage algorithms (GEMM, LU/Cholesky, N-body, Gaussian 2D convolution, radix sort, wave/heat stepping) keep intermediates device-resident within one call and automatically use Vulkan 1.1 subgroups, matching full-precision `VK_KHR_cooperative_matrix`, or FP32 `VK_KHR_ray_query` when faster.

### Math Submodules Overview
- **Arithmetic (`math/arithmetic.h`)**: `SULFUR_MATH_PI_{F32,F64}`, native scalars `sulfur_math_{abs,min,max,clamp,lerp,approx_equal,deg_to_rad,rad_to_deg,wrap_angle}_{f32,f64}`, overflow-checked `sulfur_math_abs_{i32,i64}`, and scheduled bulk `sulfur_array_{add,sub,mul,div,neg,abs,min,max,scale,add_scalar,scalar_div,clamp,lerp}_*`.
- **Vectors & Quaternions (`math/vector.h`, `math/quaternion.h`)**: `sulfur_vec{2,3,4}{f,d}_*`, `sulfur_quat{f,d}_*` (`nlerp`, `slerp`, `from_axis_angle`, `to_mat3`/`to_mat4`, `rotate_vec3`), and scheduled batch `sulfur_vec3{f,d}_array_*` / `sulfur_quat{f,d}_batch_{multiply,rotate_vec3}`.
- **Matrices & Solvers (`math/matrix.h`)**: Fixed `sulfur_mat{2,3,4}{f,d}_*`; dynamic `sulfur_matrix_{create,view,destroy}` with native `transpose`/`mul_vec`/`determinant`/`trace`/`inverse` and scheduled `sulfur_matrix_{add,sub,scale,component_multiply,multiply}`, `sulfur_mat{3,4}{f,d}_batch_multiply`, `sulfur_matrix_lu_{factor,solve}`, `sulfur_matrix_solve`, and `sulfur_matrix_cholesky`.
- **Transforms & Coordinates (`math/transform.h`, `math/coordinate.h`)**:
  - 3D/2D transforms (`sulfur_transform_relative_f32` for camera-relative FP64-to-FP32 rebasing, `sulfur_transform_spatial_f64`, `sulfur_transform_2d_*_f64`, batch `sulfur_transform_{points,directions,rotate_mat3_batch}_*`).
  - Built-in (`CARTESIAN_{2D,3D}`, `POLAR`, `CYLINDRICAL`, `SPHERICAL`, `GEODETIC`) and `CUSTOM` coordinate systems (`sulfur_coordinate_{validate,evaluate,convert,convert_bulk,convert_scheduled,vector,measure,axes_transform}_*`).
  - Hierarchical moving reference frames (`sulfur_reference_frame_{resolve,convert,kinematics,information}`).
- **Reductions, Stats, Sort, Compaction, Signal, ODE, Hash**:
  - `math/reduction.h`: `sulfur_reduce_{sum,product,min,max,mean,dot}_*`, `sulfur_reduce_integrate_midpoint_{f32,f64}`.
  - `math/statistics.h`: `sulfur_random_walk_2d_*`, `sulfur_kmeans_*`, `sulfur_histogram_*`.
  - `math/sort.h`: Global ascending in-place `sulfur_sort_{u32,u64,f32,f64}` (rejects `NaN`; diagnostics via `sulfur_math_last_sort_diagnostics`).
  - `math/compaction.h`: `sulfur_compact_*` (`GT,GE,LT,LE,EQ,NE,RANGE`; `out == NULL` queries count).
  - `math/convolution.h`, `math/fft.h`, `math/fractal.h`, `math/ode.h`: `sulfur_convolve_gaussian_2d_*`, `sulfur_fir_{lowpass,highpass,filter}_*`, `sulfur_dct2d_block_*` (8/16/32), power-of-two `sulfur_fft_1d_{f32,f64}`, `sulfur_mandelbrot_*`, `sulfur_ode_rk4_*`, `math/spherical_harmonics.h`, and `math/hash.h` (`sulfur_sha256_batch_{fixed,variable}`).

## 2. Geometry, Primitives, NURBS, and Spatial Queries (`<sulfur/math/geometry.h>`)

All geometric generation, tessellation, triangulation, normals, tangents, bounds, and intersection belong in Math (native CPU unless taking `sulfur_math_context *`):
- **Polygons, Normals & Tangents**: `sulfur_polygon_triangulate_f32` (2D with holes; caller `free()`s `indices`), `sulfur_polygon_triangulate_3d_f32` / `sulfur_polygon_triangulate_3d_ex_{f32,f64}`, `sulfur_face_{area,normal}_f32`, `sulfur_surface_normals_generate` / `_destroy`, `sulfur_surface_tangents_generate`, `sulfur_mesh_bounds_f32`, `sulfur_geometry_map_coordinates`, `sulfur_geometry_planar_texcoords_f32`.
- **2D Vector Geometry**: `sulfur_arc_to_cubics_f64`, `sulfur_bezier_{quadratic,cubic}_{bounds,flatten}_f64`, `sulfur_stroke_expand_contours_f64`, `sulfur_contours_{triangulate,free}_f64`, `sulfur_point_in_contours_f64`.
- **Spatial Primitive Meshes** (destroy with `sulfur_primitive_mesh_destroy`; upload via `sulfur_graphics_mesh_create_from_primitive` in [graphics.md](graphics.md)):
  - `sulfur_primitive_{box,sphere,ellipsoid,cylinder,cone,frustum,plane,disk,disk_xy,torus,capsule,elevation_grid,extrusion,extrusion_ex}` and `sulfur_primitive_mesh_update_bounds`.
- **NURBS Curves & Surfaces** (up to `SULFUR_NURBS_MAX_ORDER = 32`):
  - `sulfur_nurbs_knots_f64`, `sulfur_nurbs_axis_{domain,sample}`, `sulfur_nurbs_{curve,surface}_evaluate[_many]_f64`, `sulfur_nurbs_curve_polyline_f64`, `sulfur_nurbs_{curve,surface,trimmed_surface}_tessellate`, `sulfur_nurbs_boundaries_match`, and `sulfur_nurbs_subdivision_plan_{create,connect,get,destroy}` for watertight patch seams.
- **Spatial Queries & SDFs**:
  - Scalar (native): `sulfur_ray_intersect_{triangle,sphere}_{f32,f64}`, `sulfur_aabb_transform_f64`, `sulfur_convex_proximity_query_f64`, `sulfur_sdf_eval_point_{f32,f64}`.
  - Batch (scheduled via `ctx`): `sulfur_ray_intersect_{triangles,spheres}_{f32,f64}`, `sulfur_nearest_neighbors_{f32,f64}`, `sulfur_aabb_detect_collisions_{f32,f64}` (`pairs == NULL` queries count), `sulfur_sdf_grid_{f32,f64}`.

## 3. Physics & Field Simulation

### Rigid-Body Worlds (`<sulfur/physics.h>`, `//:sulfur_physics`)
- Create `sulfur_physics_context_create` -> `sulfur_physics_world_create(ctx, &cfg, &world)` (2D or 3D via `sulfur_physics_world_defaults`; FP64 default or FP32 broad-phase/storage).
- Bodies (`STATIC`, `DYNAMIC`, `KINEMATIC`): compound `sulfur_physics_shape`s (`SPHERE`, `CIRCLE`, `BOX`, `CAPSULE` along local Y, `PLANE`, `CONVEX_HULL`, static/kinematic 3D `TRIANGLE_MESH`), layer/mask filters, triggers, `continuous` CCD, sleeping. Mutate via `sulfur_physics_body_{add,remove,get,set_*,add_force,add_torque,add_impulse,add_angular_impulse}`.
- Joints (`DISTANCE`, `SPRING`, `FIXED`, `HINGE`, `SLIDER`): `sulfur_physics_joint_{add,remove}`.
- Stepping & Queries: `sulfur_physics_world_step` / `_step_seconds` (fixed-step accumulator), `sulfur_physics_world_get_contacts` (borrowed until next step/removal), `sulfur_physics_world_{raycast,overlap,sweep}`.
- Events: Subscribe on `sulfur_physics_world_events(world)` using `sulfur_physics_{collision,contact,trigger}_event_type()` (synchronous post-commit delivery; defer world mutations until after callback).
- **Scene Integration (`<sulfur/scene_physics.h>`, `//:sulfur_scene_physics`)**: `sulfur_scene_physics_create(world, &bridge)`, `sulfur_scene_physics_{body_add,bind,bind_instance,unbind}` with single transform authority (`BODY_DRIVES_OCCURRENCE` vs `OCCURRENCE_DRIVES_KINEMATIC`). Per frame: evaluate animation -> `sulfur_scene_physics_pull[_evaluated]` -> step world -> `sulfur_scene_physics_push` -> evaluate Scene (see [graphics.md](graphics.md)). The bridge converts scene axes, handedness and units to the world's: explicit shapes, velocities and joint anchors are given in scene terms; add document-authored bodies (X3D `RigidBody` via `sulfur_scene_document_visit_physics`) with `sulfur_scene_physics_body_add_authored`; convert other quantities with `sulfur_scene_physics_convert_{point,vector,pose}` (Math `sulfur_coordinate_quantity`, incl. `ANGULAR_VELOCITY`/`TORQUE` axial vectors) and query with `sulfur_scene_physics_raycast`. Never negate axes by hand or place scene objects with raw `sulfur_physics_body_add`.

### Field & Particle Solvers (`<sulfur/math/physics.h>`, `//:sulfur`)
- `sulfur_nbody_step_{f32,f64}` (all-pairs softened gravitational leapfrog, device-resident across `steps`), `sulfur_circles_step_{f32,f64}` (2D circles + walls + restitution), `sulfur_electrostatic_field_{f32,f64}`, `sulfur_heat_diffusion_2d_{f32,f64}`, `sulfur_acoustic_wave_2d_{f32,f64}` (CFL stability `(speed*dt/dx)^2 + (speed*dt/dy)^2 <= 1`), plus elastic modal vibration helpers (`sulfur_elastic_*`, `sulfur_vibration_modes_{bar,plate}`) used by physical audio synthesis.

## 4. Low-Level Escape Hatches: Compute, Scheduler, Memory, and Device

Use these **only** when `<sulfur/math.h>` does not provide the required kernel. Standalone compute needs no Windowing or Graphics.

### Native CPU Parallelism (`<sulfur/scheduler_native.h>`, `//:sulfur_scheduler_native`)
- Parallel range execution: `sulfur_scheduler_run_native(elements, work_estimate, range_fn, user)` returns active worker count (up to `SULFUR_SCHEDULER_NATIVE_MAX_WORKERS = 64`).
- Cancellable background jobs: `sulfur_scheduler_submit_native`, `_job_cancel`, `_job_cancelled`, `_job_poll`, `_job_join`, `_job_release`.

### Custom SPIR-V Compute (`<sulfur/compute.h>`, `<sulfur/memory.h>`, `//:sulfur`)
Sulfur validates precompiled SPIR-V (built at compile time with `glslc` + `spirv-val`) with static `LocalSize` (`LocalSizeId` is rejected with `SULFUR_STATUS_INVALID_PROGRAM`).
1. **Program & Pipeline**: `sulfur_compute_program_create(&desc, &program)` -> `sulfur_compute_prepare(program, &pipeline)` (logical handle; Sulfur selects compatible device and prepares resources internally).
2. **Buffers (`<sulfur/memory.h>`)**: `sulfur_buffer_create(&desc, &buf)` with `usage` (`STORAGE`, `UNIFORM`, `TRANSFER_*`, `VERTEX`, `INDEX`, `INDIRECT`) and `preference` (`AUTOMATIC`, `DEVICE`, `HOST`, `SHARED`, `UPLOAD`, `READBACK`). Transfer synchronously with `sulfur_buffer_{write,read,copy}` or map host-visible memory with `sulfur_buffer_{map,unmap}` (single active map; auto-flushes/invalidates non-coherent ranges).
3. **Execution**:
   - Single stage: `sulfur_compute_execute(pipeline, &dispatch, &timing)` (sync) or `sulfur_compute_submit` -> `sulfur_compute_wait` -> `sulfur_compute_execution_destroy` (async).
   - Dependent multi-stage resident batch: `sulfur_compute_execute_batch` / `sulfur_compute_submit_batch` with `sulfur_compute_stage.dependencies` (`READ_AFTER_WRITE`, `WRITE_AFTER_READ`, `WRITE_AFTER_WRITE`, `ALL`) inserting Vulkan memory barriers in one queue submission. Read async per-stage GPU timings via `sulfur_compute_execution_stage_times`.

### Multi-Device Adaptive Partitioning (`<sulfur/scheduler.h>`, `//:sulfur`)
Use `sulfur_scheduler` for custom 1D host-resident, data-parallel SPIR-V workloads (with optional `native_partition` CPU fallback):
- `sulfur_scheduler_create(&sched)` -> `sulfur_scheduler_execute(sched, &workload, &result)` -> `sulfur_scheduler_result_destroy(&result)` -> `sulfur_scheduler_destroy(sched)`.
- Binding modes (`sulfur_scheduler_binding`): per-element sliced input/output (`bytes_per_element > 0`, optional read-only `halo_elements`), shared broadcast (`shared_bytes > 0`), or partial reduction (`partial_bytes > 0` + `collect` callback).
- `workload.partition` must be **thread-safe and side-effect-free**. Set a distinct `profile_key` per cost regime.
- Prefer direct `sulfur_compute_*` over `sulfur_scheduler` when data stays device-resident across frames or has global barriers between stages.

### Explicit Device Inspection (`<sulfur/device.h>`, `//:sulfur`)
- Diagnostics/benchmarking only: `sulfur_device_init(&ctx)`, `sulfur_device_count`, `sulfur_device_get` (`sulfur_device_information` capabilities, limits, memory heaps, `specialized` coop-matrix/ray-query properties), `sulfur_device_open` / `sulfur_device_close`, `sulfur_device_enabled_features`, `sulfur_device_memory_stats`, `sulfur_compute_device_stats`.
- `VkInstance`, `VkDevice`, and `VkBuffer` stay opaque here; Graphics interop lives in [graphics.md](graphics.md).

## 5. Resource Lifetime & Thread-Safety Rules

- **Thread Safety**:
  - Native `sulfur_math_*` functions are stateless and thread-safe on disjoint buffers.
  - `sulfur_math_context`, `sulfur_scheduler`, `sulfur_physics_world`, `sulfur_compute_program`/`pipeline`, and `sulfur_buffer` require external serialization per handle (separate worlds or contexts may run concurrently on different threads).
- **Busy / Deferred Teardown**:
  - While an async `sulfur_compute_execution` is unwaited, `sulfur_buffer_{read,write,copy,map}` returns `SULFUR_STATUS_RESOURCE_BUSY`.
  - `sulfur_buffer_destroy` on an in-flight buffer defers `vkDestroyBuffer` until completion and invalidates the handle immediately.
  - `sulfur_compute_pipeline_destroy`, `sulfur_compute_program_destroy`, and `sulfur_device_close` return `SULFUR_STATUS_RESOURCE_BUSY` if child executions, pipelines, or buffers remain alive.
- **Strict Destruction Order**:
  1. `sulfur_compute_wait` -> `sulfur_compute_execution_destroy`
  2. `sulfur_buffer_destroy` -> `sulfur_scheduler_result_destroy` -> `sulfur_scheduler_destroy` (always **before** destroying any `sulfur_compute_program` it ran!)
  3. `sulfur_compute_pipeline_destroy` -> `sulfur_compute_program_destroy`
  4. `sulfur_scene_physics_destroy` -> `sulfur_physics_world_destroy` -> `sulfur_physics_context_destroy`
  5. `sulfur_math_context_destroy` / `sulfur_device_close` -> `sulfur_device_destroy`
