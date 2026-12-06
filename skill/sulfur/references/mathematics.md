# Mathematics and Scientific Computation

**Umbrella Header**: `<sulfur/math.h>`
**Individual Headers**: `<sulfur/math/{types,arithmetic,vector,matrix,quaternion,transform,coordinate,reduction,physics,geometry,statistics,sort,convolution,fractal,fft,ode,compaction,hash}.h>`

## 1. Native Target vs Full Target

Sulfur splits its Math library cleanly across two public Bazel targets sharing identical headers and single-owner native archives:

1. **`//:sulfur_math_native`** — Zero Vulkan, zero GPU/scheduler/pthread dependencies (`-lm` only). Owns:
   - Scalar arithmetic (`sulfur_math_*` in `arithmetic.h`)
   - Fixed 2D/3D/4D vectors (`sulfur_vec{2,3,4}{f,d}_*` in `vector.h`)
   - Fixed 2×2, 3×3, 4×4 matrices (`sulfur_mat{2,3,4}{f,d}_*`) and context-free dynamic matrix storage/ops (`sulfur_matrix_{create,view,destroy,set_identity,transpose,mul_vec,determinant,trace,inverse,approx_equal}` in `matrix.h`)
   - Scalar quaternions (`sulfur_quat{f,d}_*` in `quaternion.h`)
   - Scalar 3D/2D/spatial affine transforms and perspective/orthographic projections (`transform.h`)
   - Built-in & custom coordinate systems, `convert_f64/f32`, `convert_bulk_f64/f32`, and reference frames (`coordinate.h`)
   - Polygons, triangulation, face/surface normals, bounds, scalar ray tests, `sulfur_sdf_eval_point_*`, 2D Bézier/arc/stroke geometry, `sulfur_geometry_map_coordinates`, and all 11 spatial primitive mesh generators (`geometry.h`)
2. **`//:sulfur`** — Includes `//:sulfur_math_native` plus `sulfur_math_context`, adaptive CPU worker pools, SPIR-V shaders, and `:sulfur_execution_runtime`. Required for:
   - **Every function taking `sulfur_math_context *`** — even when called with `context == NULL`!
   - All functions in `reduction.h`, `physics.h` (including context-free `sulfur_circles_step_*`), `statistics.h`, `sort.h`, `convolution.h` (including context-free `sulfur_gaussian_kernel_*` and `sulfur_fir_{lowpass,highpass}_*`), `fractal.h`, `fft.h`, `ode.h`, `compaction.h`, and `hash.h` (including context-free `sulfur_sha256_single`), plus dynamic matrix arithmetic/GEMM/LU/Cholesky solvers.

Never link `//:sulfur` when an application only calls `//:sulfur_math_native` symbols.

## 2. Core Conventions, Precision, and Validation

- **Coordinate & Matrix Conventions**: Right-handed 3D (`+X` right, `+Y` up, `+Z` out of page), row-major storage (`m[r * cols + c]`), column-vector multiplication (`v' = M * v`, so `A * B` applies `B` then `A`), angles in **radians** (right-hand rule).
- **Quaternions**: `{x, y, z, w}` where `(x, y, z)` is vector part and `w` is scalar part; identity is `{0, 0, 0, 1}`; `q1 * q2` applies `q2` first then `q1`.
- **Projections**: `sulfur_transform_perspective_f32` and `sulfur_transform_orthographic_f32` generate right-handed Vulkan clip-space matrices for a camera looking along `−Z` with depth `[0, 1]` and screen `+Y` downward.
- **Numerical Precision (`sulfur_math_type`)**: `SULFUR_MATH_{I32,U32,I64,U64,F32,F64}`. Requested precision (`FP32` or `FP64`) is **never** silently downgraded (for example, FP32/FP64 GEMM never substitutes FP16/BF16 cooperative matrices).
- **`approx_equal`**: Returns `false` for `NaN`, `true` for matching signed infinities, and tests `|a - b| <= abs_tol + rel_tol * max(|a|, |b|)`.
- **Aliasing**: Element-wise bulk array ops, sorting, FFT, ODE RK4, compaction, LU/Cholesky, Gaussian 2D convolution, FIR filtering, and 2D block DCT allow exact in-place (`out == in`) execution and reject partial byte-range overlaps with `SULFUR_STATUS_INVALID_ARGUMENT`. Disjoint output is required where documented (e.g., `sulfur_nearest_neighbors_*`, `sulfur_sha256_batch_*`).

## 3. Execution Context and Diagnostics (`<sulfur/math.h>`)

```c
sulfur_math_context *ctx = NULL;
sulfur_math_context_create(&ctx); /* Lazily initializes scheduler only when beneficial */
sulfur_array_add_f64(ctx, a, b, out, count); /* Pass NULL instead of ctx to force native CPU */
sulfur_math_diagnostics diag;
sulfur_math_last_diagnostics(ctx, &diag);
sulfur_math_context_destroy(ctx);
```
- Passing `NULL` executes directly on native CPU with zero context or Vulkan initialization.
- Passing `ctx` selects between single/multithreaded native CPU (`SULFUR_MATH_EXECUTION_NATIVE`) and Vulkan compute/scheduler (`SULFUR_MATH_EXECUTION_SCHEDULED`), keeping multi-stage intermediates device-resident within a single public call where supported (GEMM, LU/Cholesky, N-body, Gaussian convolution, radix sort).
- `sulfur_math_diagnostics` reports `path`, timings (`elapsed_seconds`, `initialization_seconds`, `preparation_seconds`, `buffer_setup_seconds`, `upload_seconds`, `compute_host_seconds`, `compute_device_seconds`, `readback_seconds`), device/partition counts, `queue_submissions`, `dispatches`, `memory_barriers`, `upload_bytes`, `readback_bytes`, `cross_device_bytes`, `device_resident`, `native_workers`, `variant[64]`, `selection_reason[128]`, and `exclusion_reason[128]`.
- Specialized hardware paths:
  - **Vulkan 1.1 Subgroups**: Used automatically for reductions, dot products, midpoint integration, and GPU radix sort when supported; falls back to Vulkan 1.0 shared memory.
  - **`VK_KHR_cooperative_matrix`**: Discovered and used only when full-precision modes match; otherwise excluded with diagnostic reason.
  - **`VK_KHR_ray_query`**: Used automatically for FP32 `sulfur_ray_intersect_triangles_f32` when faster than compute traversal; FP64 stays on double-precision compute shader.

## 4. Complete Module Summary

### `math/arithmetic.h`
- Constants: `SULFUR_MATH_PI_F32`, `SULFUR_MATH_PI_F64`.
- Native scalars: `sulfur_math_{abs,min,max,clamp,lerp,approx_equal,deg_to_rad,rad_to_deg,wrap_angle}_{f32,f64}`; `sulfur_math_{min,max,clamp}_{i32,u32,i64,u64}`; overflow-checked `sulfur_math_abs_{i32,i64}(val, &out)` (rejects `INT32_MIN`/`INT64_MIN`).
- Scheduled arrays (`ctx`): `sulfur_array_{add,sub,mul,div,neg,abs,min,max,scale,add_scalar,scalar_div,clamp,lerp}_{f32,f64}`, `sulfur_array_{add,sub,mul,div}_{i32,u32,i64,u64}`.

### `math/vector.h`
- Types: `sulfur_vec{2,3,4}{f,d}`.
- Native scalars: `make`, `add`, `sub`, `neg`, `scale`, `div_scalar`, `mul`, `div`, `dot`, `cross` (`vec3f`/`vec3d` only), `length_sq`, `length`, `distance_sq`, `distance`, `normalize`, `project`, `reject`, `lerp`, `angle`, `approx_equal`.
- Scheduled arrays (`ctx`): `sulfur_vec3{f,d}_array_{add,sub,scale,normalize,dot,cross,length,lerp}`.

### `math/matrix.h`
- Fixed types: `sulfur_mat{2,3,4}{f,d}` (`identity`, `add`, `sub`, `scale`, `component_mul`, `transpose`, `mul_vec`, `mul`, `determinant`, `trace`, `inverse`, `approx_equal`). Fixed 3×3/4×4 `inverse` uses FP64 partial pivoting with `1e-12` singularity threshold.
- Dynamic `sulfur_matrix`: `sulfur_matrix_create(rows, cols, type, &mat)` (owned) or `sulfur_matrix_view(rows, cols, type, data, &mat)` (borrowed; `sulfur_matrix_destroy(&mat)` frees `data` only if `owned`).
  - Context-free (`//:sulfur_math_native`): `set_identity`, `transpose`, `mul_vec`, `determinant`, `trace`, `inverse`, `approx_equal`.
  - Scheduled (`//:sulfur`): `sulfur_matrix_{add,sub,scale,component_mul,multiply}`, `sulfur_mat{3,4}{f,d}_batch_mul`.
  - Numerical linear solvers (`//:sulfur`):
    - `sulfur_matrix_lu_factor(ctx, a, lu, pivots, &sign)` — `P * A = L * U` with partial pivoting (`SULFUR_STATUS_INVALID_RANGE` if singular).
    - `sulfur_matrix_lu_solve(ctx, lu, pivots, b, x)` — solves `(P * A) * X = P * B` for `N × nrhs`.
    - `sulfur_matrix_solve(ctx, a, b, x)` — combined LU factor + solve `A * X = B`.
    - `sulfur_matrix_cholesky(ctx, a, l)` — blocked `A = L * L^T` for symmetric positive-definite `A` (symmetry checked within `1e-5 * scale` FP32 / `1e-12 * scale` FP64).

### `math/quaternion.h` & `math/transform.h`
- Quaternions (`sulfur_quat{f,d}`): `make`, `identity`, `add`, `sub`, `scale`, `mul`, `length_sq`, `length`, `normalize`, `conjugate`, `inverse`, `dot`, `from_axis_angle`, `to_axis_angle`, `to_mat3`, `to_mat4`, `from_mat3`, `rotate_vec3`, `nlerp`, `slerp`, `approx_equal`; batch (`ctx`): `sulfur_quat{f,d}_batch_{mul,rotate_vec3}`.
- Transforms:
  - 3D FP32/FP64: `is_affine`, `widen_f32`, `sulfur_transform_relative_f32(mat4d, origin_vec3d, &mat4f)`, `sulfur_transform_spatial_f64(&spatial, &mat4d)` (composes `T * C * R * SR * S * SR^-1 * C^-1`), `translation`, `scale_uniform`, `scale`, `rotate_{x,y,z}`, `rotate_axis`, `from_quat`, `compose`, `perspective_f32`, `orthographic_f32`, `inverse`, `point`, `direction`, `normal_matrix_f32`.
  - 2D FP64 (`sulfur_mat3d`): `sulfur_transform_2d_{translation,scale,rotation,rotation_about,skew_x,skew_y,matrix,point,direction,bounds}_f64`, `sulfur_transform_2d_to_mat4f`.
  - Batch (`ctx`): `sulfur_transform_{points,directions,rotate_mat3_batch}_{f32,f64}`.

### `math/reduction.h`, `math/statistics.h`, `math/sort.h`, `math/compaction.h`, `math/hash.h` (`//:sulfur`)
- **Reductions**: `sulfur_reduce_{sum,product,min,max,mean,dot}_{f32,f64}` (compensated summation), `sulfur_reduce_{sum,min,max}_{i32,u32,i64,u64}`, `sulfur_reduce_integrate_midpoint_{f32,f64}(ctx, SULFUR_MATH_INTEGRAND_PI_RATIONAL, a, b, intervals, &out)`.
- **Statistics**:
  - `sulfur_random_walk_2d_{f32,f64}(ctx, trials, steps, seed, &stats)` — deterministic counter-based PRNG ensemble.
  - `sulfur_kmeans_{f32,f64}(ctx, points, point_count, dims, k, max_iterations, tolerance, centroids, assignments, &result_out)`.
  - `sulfur_histogram_{i32,u32,i64,u64,f32,f64}(ctx, values, count, min_val, max_val, bin_count, bins_out)`.
- **Sorting**: `sulfur_sort_{u32,u64,f32,f64}(ctx, values, count)` — global ascending in-place sort; total IEEE-754 float order (`-Inf < negatives < -0.0 < +0.0 < positives < +Inf`, `NaN` rejected without mutating input). Query per-stage histogram/prefix/scatter diagnostics via `sulfur_math_last_sort_diagnostics(ctx, &sort_diag)`.
- **Compaction**: `sulfur_compact_{i32,u32,i64,u64,f32,f64}(ctx, in, count, op, thresh_a, thresh_b, out, out_capacity, &out_count)` with `SULFUR_COMPACT_{GT,GE,LT,LE,EQ,NE,RANGE}`. Pass `out == NULL, out_capacity == 0` for a count query.
- **Native cryptography** includes one-shot `sulfur_sha256_single`, streaming `sulfur_sha256_init` / `sulfur_sha256_update` / `sulfur_sha256_finish`, and `sulfur_ed25519_verify`. Link `//:sulfur_math_native` or the SDK `sulfur-math` package. Scheduled and Vulkan hash batches use `sulfur_sha256_batch_fixed` and `sulfur_sha256_batch_variable`.

### `math/convolution.h`, `math/fft.h`, `math/fractal.h`, `math/ode.h` (`//:sulfur`)
- **Convolution / Signal / DCT**:
  - `sulfur_gaussian_kernel_{f32,f64}` and halo-aware clamp-to-edge `sulfur_convolve_gaussian_2d_{f32,f64}(ctx, in, out, width, height, radius, sigma, passes)`.
  - Hamming windowed-sinc `sulfur_fir_{lowpass,highpass}_{f32,f64}(taps, normalized_cutoff, coeffs)` (`0 < cutoff < 0.5`) and causal `sulfur_fir_filter_{f32,f64}`.
  - Orthonormal 2D block DCT-II / DCT-III `sulfur_dct2d_block_{f32,f64}` for `block_size` in `{8, 16, 32}`.
- **FFT**: `sulfur_fft_1d_{f32,f64}(ctx, in, out, length, batch_count, SULFUR_FFT_{FORWARD,INVERSE})` for power-of-two `length` (`1/N` scaled inverse).
- **Fractals**: `sulfur_mandelbrot_{f32,f64}(ctx, width, height, min_x, max_x, min_y, max_y, max_iterations, iterations)`.
- **ODE Integration**: `sulfur_ode_rk4_{f32,f64}` classical 4th-order Runge-Kutta ensemble integrator for `SULFUR_ODE_{HARMONIC,DAMPED_HARMONIC,LORENZ,LOTKA_VOLTERRA}`.

### `math/coordinate.h`, `math/geometry.h`, `math/physics.h`
- Covered in detail in [coordinate-systems.md](coordinate-systems.md), [mesh-construction.md](mesh-construction.md), [primitive-geometry.md](primitive-geometry.md), and [physics.md](physics.md).
