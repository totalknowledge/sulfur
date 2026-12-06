# Physics and Scientific Simulation

**Primary Header**: `<sulfur/math/physics.h>`
**Supporting Headers**: `<sulfur/math/ode.h>`, `<sulfur/math/geometry.h>`, `<sulfur/math/coordinate.h>`
**Bazel Targets**: `//:sulfur` (required for all `<sulfur/math/physics.h>` and `<sulfur/math/ode.h>` functions); `//:sulfur_math_native` (sufficient for reference-frame kinematics and scalar ray/SDF queries)

> **Important Scope Distinction**: Sulfur **does not** provide a monolithic rigid-body physics engine, constraint/joint graph, 3D narrow-phase contact manifold solver, or scene-coupled physics world. Instead, Sulfur provides verified numerical simulation kernels and geometric/kinematic building blocks over **caller-owned arrays**, leaving simulation state ownership, broad/narrow orchestration, and scene transform application under explicit application control.

*(Note: `src/physics/` in the repository is an empty directory; all implemented physics kernels reside in `src/math/physics/` and are linked via `//:sulfur`.)*

## 1. Higher-Level Simulation Operations (`<sulfur/math/physics.h>`)

### Gravitational All-Pairs N-Body (`sulfur_nbody_step_f32` / `sulfur_nbody_step_f64`)
```c
sulfur_status sulfur_nbody_step_f64(
    sulfur_math_context *context, uint64_t count,
    sulfur_vec3d *positions, sulfur_vec3d *velocities,
    const double *masses, double g, double softening,
    double dt, uint32_t steps);
```
- **Algorithm**: Direct all-pairs softened gravitational leapfrog integration across `steps` time steps (`r^2 + softening^2`).
- **Execution**: Accepts `NULL` for native CPU or `sulfur_math_context *` for adaptive CPU/Vulkan execution. On Vulkan, positions and velocities stay **device-resident** in ping-pong buffers across all `steps` in a single batched submission (or multi-device heterogeneous step exchange when beneficial).
- **Units**: Unit-agnostic (`g`, `positions`, `velocities`, `masses`, and `dt` must use consistent caller-chosen units, such as SI or AU/years/solar masses as in `benchmarks/gravity/gravity_bench.c`).

### 2D Circle Kinematics, Contacts, and Restitution (`sulfur_circles_step_f32` / `sulfur_circles_step_f64`)
```c
sulfur_status sulfur_circles_step_f32(
    sulfur_vec2f *positions, sulfur_vec2f *velocities,
    const float *radii, const float *inverse_masses,
    uint32_t count, const sulfur_circle_step_config_f32 *config);
```
- **Capabilities**: Advances 2D circles under constant `config->acceleration` across `substeps`, enforces containment against axis-aligned `config->min` / `config->max` walls, and resolves pairwise circle-circle penetration and impulse restitution (`config->restitution`, `config->restitution_velocity_threshold`) across `config->solver_iterations`.
- **Masses & Contacts**: `inverse_masses[i] == 0` makes circle `i` immovable (infinite mass). Coincident circle centers resolve along `+X`.
- **Execution & Linkage**: Context-free native CPU routine, **but compiled in `//:sulfur`** (`src/math/physics/physics.c`), so link `//:sulfur`. Requires no graphics context.

### 3D Electrostatic Field & Potential (`sulfur_electrostatic_field_f32` / `sulfur_electrostatic_field_f64`)
```c
sulfur_status sulfur_electrostatic_field_f64(
    sulfur_math_context *context,
    const sulfur_vec3d *charge_positions, const double *charges, uint32_t charge_count,
    const sulfur_vec3d *obs_positions, uint64_t obs_count,
    double k_e, double softening,
    sulfur_vec3d *field_out, double *potential_out);
```
- Evaluates softened Coulomb electric field vectors `field_out` and scalar potentials `potential_out` at `obs_count` observation points from `charge_count` point charges (`NULL` or scheduled `context`).

### 2D Explicit Heat Diffusion (`sulfur_heat_diffusion_2d_f32` / `sulfur_heat_diffusion_2d_f64`)
```c
sulfur_status sulfur_heat_diffusion_2d_f64(
    sulfur_math_context *context, const double *initial, double *out,
    uint32_t width, uint32_t height, double alpha,
    double dx, double dy, double dt, uint32_t steps,
    sulfur_heat_boundary boundary);
```
- Finite-difference 2D heat equation solver across `steps` steps with `SULFUR_HEAT_BC_DIRICHLET` (fixed boundary values) or `SULFUR_HEAT_BC_NEUMANN` (zero normal derivative / insulated boundaries). Supports `initial == out`.

## 2. Mathematical, Kinematic, and Spatial Building Blocks

Combine `<sulfur/math/physics.h>` with these existing Math APIs instead of reimplementing them:

| Capability | Existing Sulfur API | Header & Target |
| --- | --- | --- |
| **Reference-frame kinematics** (position, velocity, Coriolis/centrifugal/frame acceleration) | `sulfur_reference_frame_kinematics` | `math/coordinate.h` (`//:sulfur_math_native`) |
| **Coordinate velocity/displacement/normal mapping** | `sulfur_coordinate_vector_f64` *(Note: nonlinear `ACCELERATION` and `FORCE` return `SULFUR_STATUS_UNSUPPORTED`)* | `math/coordinate.h` (`//:sulfur_math_native`) |
| **3D broad-phase AABB-AABB collision detection** | `sulfur_aabb_detect_collisions_f32` / `_f64` (exact closed-interval canonical `(a < b)` pairs; supports `pairs == NULL, pair_capacity == 0` count query) | `math/geometry.h` (`//:sulfur`) |
| **World-space AABB transformation** | `sulfur_aabb_transform_f64` (or `sulfur_scene_instance_get_bounds`) | `math/geometry.h` / `scene.h` (`//:sulfur_math_native` / `//:sulfur_scene`) |
| **Ray-triangle & ray-sphere queries** | `sulfur_ray_intersect_triangle_{f32,f64}`, `sulfur_ray_intersect_sphere_{f32,f64}` (scalar: `//:sulfur_math_native`); `sulfur_ray_intersect_triangles_{f32,f64}` (with FP32 `VK_KHR_ray_query` BVH support), `sulfur_ray_intersect_spheres_{f32,f64}` (batch: `//:sulfur`) | `math/geometry.h` |
| **Exact 3D nearest-neighbor search** | `sulfur_nearest_neighbors_{f32,f64}` | `math/geometry.h` (`//:sulfur`) |
| **3D Signed Distance Fields (sphere/box/capsule CSG union)** | `sulfur_sdf_eval_point_{f32,f64}` (`//:sulfur_math_native`), `sulfur_sdf_grid_{f32,f64}` (`//:sulfur`) | `math/geometry.h` |
| **Ensemble ODE integration (RK4)** | `sulfur_ode_rk4_{f32,f64}` (`HARMONIC`, `DAMPED_HARMONIC`, `LORENZ`, `LOTKA_VOLTERRA`) | `math/ode.h` (`//:sulfur`) |
| **3D Rigid-Body Dynamics** | **Not implemented as a turnkey solver.** Build custom rigid-body state using `sulfur_vec3d`, `sulfur_quatd`, `sulfur_mat3d_inverse` (inertia tensor inversion), `sulfur_aabb_detect_collisions_*`, and `sulfur_sdf_*` / ray queries, or report the gap if general convex contact manifolds are required. | — |

## 3. Workflows: Headless Simulation and Optional Vulkan Visualization

### Headless Scientific Simulation
1. Link only `//:sulfur` (and optionally `//:sulfur_scene` if hierarchical frames are needed). Do **not** initialize `sulfur_graphics_context` or `sulfur_window_context`.
2. Allocate caller-owned state arrays (`positions`, `velocities`, `masses` or grid arrays) and optionally create one reusable `sulfur_math_context *` via `sulfur_math_context_create(&ctx)`.
3. Step the simulation in a deterministic fixed-dt loop (`sulfur_nbody_step_f64`, `sulfur_heat_diffusion_2d_f64`, `sulfur_ode_rk4_f64`, or `sulfur_circles_step_f64`), inspecting invariants (total energy, momentum, `sulfur_math_last_diagnostics`) as needed.
4. Destroy `ctx` with `sulfur_math_context_destroy(ctx)` and `free` caller-owned arrays.

### Coupled Simulation + Vulkan Visualization
Keep simulation state authoritative on its own arrays or `sulfur_scene_instance` placements, never coupling physics math to frame rate:
- **2D Planar Example (`examples/window/balls.c`)**: Accumulates elapsed wall time into fixed `dt` steps calling `sulfur_circles_step_f32`, then draws circles into a `sulfur_window` target via `sulfur_graphics_fill_ellipse`.
- **3D Orbital + Reference Frame Example (`examples/graphics/coordinate_scene.c`, `bazel run //examples/graphics:showcase -- --demo planetary_frames`)**: Steps FP64 bodies with `sulfur_nbody_step_f64`, updates `sulfur_scene_instance` placements in planet-centered and rotating geodetic frames (`sulfur_scene_instance_update_at`), and renders occurrences camera-relatively via `sulfur_graphics_scene_renderer_draw` (`//:sulfur_graphics_scene`).
