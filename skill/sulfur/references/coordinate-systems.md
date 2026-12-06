# Coordinate Systems and Reference Frames

**Headers**: `<sulfur/math/coordinate.h>`, `<sulfur/math/transform.h>`, `<sulfur/math/geometry.h>`, `<sulfur/scene.h>`
**Bazel Targets**:
- `//:sulfur_math_native` — All charts, validation, forward/inverse/normalize/Jacobian/inverse-Jacobian/metric evaluations, `convert_f64/f32`, `convert_bulk_f64/f32`, vector/measure mappings, reference frames, kinematics, `sulfur_transform_relative_f32`, `sulfur_transform_spatial_f64`, and `sulfur_geometry_map_coordinates`.
- `//:sulfur` — Adds `sulfur_coordinate_convert_scheduled_f64(context, ...)` (adaptive multithreaded CPU / GPU affine conversion).
- `//:sulfur_scene` — Scene-level coordinate defaults, `sulfur_scene_placement`, moving reference-frame invalidation, FP64 world evaluation, and `sulfur_scene_instance_get_render_transform`.

Do **not** assume every Sulfur application uses Cartesian coordinates, meters, or a fixed global `+Y` or `+Z` up axis.

## 1. Five Distinct Spatial Concepts

Keep these five concepts strictly separated:

1. **Native coordinates**: Tuples in a chart's parameter space (e.g., `(r, azimuth)` in Polar, `(lat, lon, alt)` in Geodetic, `(r, inclination, azimuth)` in Spherical).
2. **Cartesian embedding**: Right-handed 2D `(X, Y)` or 3D `(X, Y, Z)` space into which a chart maps via `SULFUR_COORDINATE_FORWARD`. Angles are always **radians**; azimuth rotates from `+X` toward `+Y` viewed from `+Z` (so cylindrical height and geodetic/spherical north pole align with `+Z` in the chart's own embedding!).
3. **Reference-frame transformations (`sulfur_reference_frame`)**: Place, orient (`sulfur_quatd`), scale (`units`), and optionally animate (`motion`, `derivatives`) a local chart's Cartesian embedding inside a parent frame or world root—allowing any scene up/front orientation (e.g., rotating geodetic `+Z` north into a `+Y`-up or surface-local East-North-Up frame).
4. **Scene orientation (`sulfur_scene_axes`, `unit_meters`)**: Metadata on `sulfur_scene_asset` recording `right`, `up`, `front` (`SULFUR_SCENE_AXIS_*`) and physical meters per unit (`sulfur_scene_set_unit_meters`, or FBX `target_axes` / `target_unit_meters`).
5. **Rendering coordinates**: Single-precision (`FP32`) camera-relative coordinates passed to Vulkan after subtracting an `FP64` camera/world origin in double precision (`sulfur_transform_relative_f32` or `sulfur_scene_instance_get_render_transform`), preventing catastrophic FP32 jitter at planetary/astronomical scales (`10^12+` units).

## 2. Built-In and Custom Coordinate Charts (`sulfur_coordinate_system`)

Passing `NULL` for `const sulfur_coordinate_system *` always denotes **`SULFUR_COORDINATE_CARTESIAN_3D`**.

| `sulfur_coordinate_kind` | Dim / Embed | Native Component Order | Domain, Periodicity & Singularities |
| --- | --- | --- | --- |
| `SULFUR_COORDINATE_CARTESIAN_2D` | 2 / 2 | `(x, y)` | Finite reals in XY plane |
| `SULFUR_COORDINATE_CARTESIAN_3D` | 3 / 3 | `(x, y, z)` | Finite reals in 3D space |
| `SULFUR_COORDINATE_POLAR` | 2 / 2 | `(radius, azimuth)` | `radius >= 0`; azimuth period `2π`, wrapped to `[−π, π)`; singular at `radius == 0` (inverse sets `azimuth = 0`) |
| `SULFUR_COORDINATE_CYLINDRICAL` | 3 / 3 | `(radius, azimuth, z)` | `radius >= 0`; azimuth period `2π`, wrapped to `[−π, π)`; singular on `radius == 0` (`±Z` axis) |
| `SULFUR_COORDINATE_SPHERICAL` | 3 / 3 | `(radius, inclination, azimuth)` | `radius >= 0`, `inclination ∈ [0, π]` from `+Z`, `azimuth` period `2π` in `[−π, π)`; singular at `radius == 0` or `inclination ∈ {0, π}` |
| `SULFUR_COORDINATE_GEODETIC` | 3 / 3 | `(latitude, longitude, altitude)` | Requires positive `equatorial_radius` (`a`) and `polar_radius` (`b`) in same length units as `altitude` (supports spherical, oblate, and prolate ellipsoids); `latitude ∈ [−π/2, π/2]`, `longitude` period `2π` in `[−π, π)`, `altitude > −min_principal_curvature_radius`; singular at poles (`|lat| == π/2`), center `(0,0,0)` has no inverse |
| `SULFUR_COORDINATE_CUSTOM` | `custom->dimensions` / `custom->embedding_dimensions` | Caller-defined | Caller supplies `sulfur_coordinate_custom` callbacks (`forward`, `inverse`, `normalize`, `jacobian`, `inverse_jacobian`, `metric`, `validate`, `singular`), optional `periods[]`, `user`, and `thread_safe` |

### Operations & Conversions
- Query metadata: `sulfur_coordinate_dimensions`, `sulfur_coordinate_embedding_dimensions`, `sulfur_coordinate_supports(sys, op)`, `sulfur_coordinate_validate_f64`, `sulfur_coordinate_period`, `sulfur_coordinate_is_singular`.
- Evaluate one operator (`SULFUR_COORDINATE_{FORWARD,INVERSE,NORMALIZE,JACOBIAN,INVERSE_JACOBIAN,METRIC}`): `sulfur_coordinate_evaluate_f64(sys, op, input, output)`.
  - Row-major shapes: Jacobian is `embedding × native`, inverse Jacobian is `native × embedding`, metric tensor $g_{ij} = J^T J$ is `native × native`.
- Convert between two charts with matching embedding dimensions:
  - `sulfur_coordinate_convert_f64`, `sulfur_coordinate_convert_bulk_f64`, `sulfur_coordinate_convert_f32`, `sulfur_coordinate_convert_bulk_f32` (FP32 uses FP64 intermediates).
  - `sulfur_coordinate_convert_scheduled_f64(ctx, from, to, in, out, count)` (`//:sulfur`): uses multithreaded CPU (or Vulkan affine path for Cartesian), partitioning custom charts only when `custom->thread_safe == true`.
  - Exact in-place (`in == out`) is allowed when dimensions match; partial overlap returns `SULFUR_STATUS_INVALID_ARGUMENT`.

## 3. Differential Quantities and Local Metrics

Never apply point-conversion formulas (`FORWARD`) to velocities, directions, or surface normals!

- **`sulfur_coordinate_vector_f64(sys, native_point, quantity, native_vec, &cartesian_out)`**:
  - `SULFUR_COORDINATE_DISPLACEMENT` / `SULFUR_COORDINATE_VELOCITY`: maps native coordinate differentials/rates $(\dot{q})$ via the Jacobian $J \dot{q}$.
  - `SULFUR_COORDINATE_DIRECTION`: maps via $J v$ and normalizes to a unit Cartesian vector.
  - `SULFUR_COORDINATE_NORMAL`: maps covectors/surface normals via $(J^{-1})^T n$ and normalizes (fails at singular points where $J^{-1}$ is undefined).
  - `SULFUR_COORDINATE_ACCELERATION` / `SULFUR_COORDINATE_FORCE`: supported on Cartesian charts; **returns `SULFUR_STATUS_UNSUPPORTED` on nonlinear charts** (use `sulfur_reference_frame_kinematics` for moving-frame accelerations).
- **`sulfur_coordinate_measure_f64(sys, native_point, dimension, directions, &measure)`**:
  - Evaluates local differential arc length (`dimension == 1`), surface area element (`dimension == 2`), or volume element (`dimension == 3`) from `dimension` native tangent vectors using $\sqrt{\det(V^T G V)}$ where $G$ is the metric tensor. Does **not** integrate global geodesics.
- **Nonlinear Mesh Warping (`sulfur_geometry_map_coordinates`, `math/geometry.h`)**:
  - Maps tessellated FP64 native vertex positions (`source->positions`), optional `normals` (via Jacobian/cofactor) and `tangents`, subtracts `source->origin` in FP64 before writing FP32 `output`, flips triangle winding if the mapping consistently reverses orientation, rejects singular or mixed-orientation triangles, and recomputes `sulfur_mesh_bounds`.

## 4. Reference Frames and Kinematics (`sulfur_reference_frame`)

```c
sulfur_reference_frame surface_frame = {
    .parent = &planet_frame,          /* NULL = world root */
    .coordinates = &geodetic_wgs84,   /* NULL = Cartesian 3D */
    .origin = {lat_rad, lon_rad, 0.0},/* Expressed in parent->coordinates! */
    .orientation = rot_quatd,         /* Local-to-parent rotation */
    .units = 1.0,                     /* Scale factor into parent's length units */
    .motion = spin_callback,          /* Optional time-dependent local mat4d offset */
    .derivatives = spin_deriv_cb,     /* Optional dM/dt and d²M/dt² (bottom row must be 0) */
    .user = &spin_params,
    .revision = 1,                    /* Increment whenever frame parameters change! */
};
```
- `sulfur_reference_frame_resolve(frame, time, &world_mat4d)`: resolves local Cartesian embedding to root world space.
- `sulfur_reference_frame_convert(from, to, time, point, &result)`: converts `point` from `from` to `to` through their **lowest common ancestor** frame to avoid precision loss from cancelling huge shared translations! A 2D frame embeds in `z = 0` of its 3D parent; converting into a 2D target requires the point to lie on that plane within FP64 tolerance.
- `sulfur_reference_frame_kinematics(frame, time, &native_kin, include_accel, &world_kin)`: combines native coordinate position/velocity (and Cartesian local acceleration) with frame `motion` and `derivatives` ($\dot{M}, \ddot{M}$) to produce world position, velocity, and acceleration.

## 5. Scene Coordinate Placement and Camera-Relative Rendering (`<sulfur/scene.h>`)

For scene composition, rely on the axis and unit conversions in [Scene attachment](scene.md). For native mathematical use, `sulfur_coordinate_axes_transform_f64` in `<sulfur/math/coordinate.h>` converts signed axis permutations, including reflections. Use signed values from 1 through 3 for X, Y and Z. In `<sulfur/math/transform.h>`, `sulfur_transform_decompose_trs_f64` returns translation, rotation and signed scale for a representable FP64 affine TRS matrix. Check its status when given a transform that might have shear or degenerate scale. Both are available with `//:sulfur_math_native` or SDK `sulfur-math`.

- Set a scene's default chart at creation (`sulfur_scene_create(&chart, &scene)`), or set per-definition / per-occurrence `sulfur_scene_placement`:
  - `sulfur_scene_instance_set_definition_placement` / `sulfur_scene_instance_set_placement`
  - When `placement.enabled == true`, Scene promotes evaluation to **FP64 spatial mode**, converts `placement.position` using `placement.coordinates` (falling back to `placement.frame->coordinates`, then `asset->coordinates`), resolves `placement.frame` at `time`, and composes it with the node's local transform.
  - Note: An explicit `placement.frame` resolves spatially relative to that frame and the scene root while `node.parent` still governs hierarchy and visibility inheritance!
- **Dirty-state & Time Evaluation**:
  - Call `sulfur_scene_instance_update_at(instance, time)` (advancing `time` automatically re-evaluates moving frames and their dependents).
  - If you mutate a borrowed `sulfur_reference_frame` or `sulfur_coordinate_system`, increment `frame->revision` / `placement.revision` (or call `sulfur_scene_instance_invalidate(instance, node)`) before updating.
- **Camera-Relative Rendering**:
  - Retrieve world FP64 matrices with `sulfur_scene_instance_get_world_f64(instance, node, &world, &geometry_world)`.
  - Convert to Vulkan FP32 model matrices relative to an FP64 camera `origin` via `sulfur_scene_instance_get_render_transform(instance, node, camera_origin, &model_f32)` (or pass `camera.origin` directly to `sulfur_graphics_scene_renderer_draw` / `sulfur_graphics_draw_scene_mesh`).

See `examples/math/coordinates.c` and `examples/graphics/coordinate_scene.c` (`mixed_coordinates`, `planetary_frames`, `custom_coordinates`).
