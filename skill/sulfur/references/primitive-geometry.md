# Spatial Primitive Geometry

**Headers**: `<sulfur/math/geometry.h>` (generators & cleanup), `<sulfur/mesh.h>` (`sulfur_mesh_asset_from_primitive`)
**Bazel Targets**: `//:sulfur_math_native` (or `//:sulfur`) for generation; add `//:sulfur_mesh` when converting to `sulfur_mesh_asset`.

All primitive generators are pure native CPU routines requiring no Vulkan or Graphics context.

## 1. Primitive Generators

| Function | Parameters / Descriptor | Orientation & Seam Conventions | Sections (`sulfur_primitive_surface`) |
| --- | --- | --- | --- |
| `sulfur_primitive_box(&desc, &opts, &mesh)` | `width`, `height`, `depth`; `x_segments`, `y_segments`, `z_segments` (`>= 1`); `faces` bitmask (`SULFUR_BOX_POSITIVE_X`..`NEGATIVE_Z`, `SULFUR_BOX_ALL_FACES = 63U`) | Centered at origin; sharp face normals and independent `[0,1]` UVs per face | Up to 6 sections (`POSITIVE_X`..`NEGATIVE_Z`) |
| `sulfur_primitive_sphere(radius, longitude, latitude, &opts, &mesh)` | `radius`; `longitude >= 3`, `latitude >= 2` | Centered at origin, poles at `±Y`, seam starts at `+X` advancing toward `−Z` | 1 (`SULFUR_PRIMITIVE_SURFACE`) |
| `sulfur_primitive_ellipsoid(radii, longitude, latitude, &opts, &mesh)` | `sulfur_vec3f radii`; `longitude >= 3`, `latitude >= 2` | Semi-axes along `(±X, ±Y, ±Z)`, `+Y` poles, analytical ellipsoid normals | 1 (`SULFUR_PRIMITIVE_SURFACE`) |
| `sulfur_primitive_cylinder(radius, height, radial_segments, vertical_segments, surfaces, &opts, &mesh)` | `radius`, `height`; `radial_segments >= 3`, `vertical_segments >= 1`; `surfaces` bitmask (`SULFUR_REVOLVED_{SIDE,TOP,BOTTOM,ALL_SURFACES}`) | Axis along `Y` (`[-height/2, +height/2]`); caps have separate vertices/normals/planar UVs | Up to 3 (`SIDE`, `TOP`, `BOTTOM`) |
| `sulfur_primitive_cone(radius, height, radial_segments, vertical_segments, surfaces, &opts, &mesh)` | `radius` (bottom), `height`; `radial_segments >= 3`, `vertical_segments >= 1`; `surfaces` bitmask (`SIDE`, `BOTTOM`) | Apex at `+height/2`, base at `−height/2` along `+Y` | Up to 2 (`SIDE`, `BOTTOM`) |
| `sulfur_primitive_frustum(&desc, &opts, &mesh)` | `bottom_radius`, `top_radius` (one may be `0`, not both), `height`; `radial_segments >= 3`, `vertical_segments >= 1`; `surfaces` bitmask | Axis along `+Y` (`[-height/2, +height/2]`) | Up to 3 (`SIDE`, `TOP`, `BOTTOM`) |
| `sulfur_primitive_plane(&desc, &opts, &mesh)` | `width`, `height`; `x_segments >= 1`, `y_segments >= 1`; `normal`, `up` (non-collinear); `double_sided` | Centered at origin; orthonormalized from caller's `normal` and in-plane `up` | 1 (`FRONT`) or 2 (`FRONT`, `BACK`) |
| `sulfur_primitive_disk(&desc, &opts, &mesh)` | `inner_radius` (`>= 0`, `< outer_radius`), `outer_radius`; `radial_segments >= 1`, `angular_segments >= 3`; `start_angle`, `end_angle` (radians, span `∈ [1e-7, 2π]`) | Lies in `XZ` plane (`y = 0`) with `+Y` normal; angle `0` at `+X` toward `−Z` | 1 (`SULFUR_PRIMITIVE_DISK`) |
| `sulfur_primitive_torus(major_radius, minor_radius, major_segments, minor_segments, &opts, &mesh)` | `minor_radius < major_radius`; `major_segments >= 3`, `minor_segments >= 3` | Ring in `XZ` plane around `Y` axis | 1 (`SULFUR_PRIMITIVE_SURFACE`) |
| `sulfur_primitive_capsule(radius, cylinder_height, radial_segments, hemisphere_segments, &opts, &mesh)` | `radius`, `cylinder_height >= 0`; `radial_segments >= 3`, `hemisphere_segments >= 1` | Axis along `+Y`; total height is `cylinder_height + 2 * radius`; arc-length V coordinates | 1 (`SULFUR_PRIMITIVE_SURFACE`) |
| `sulfur_primitive_elevation_grid(&desc, &opts, &mesh)` | `samples[columns * rows]` (`columns >= 2`, `rows >= 2`), optional `colors[columns * rows]`, `spacing_x`, `spacing_z`, `height_scale`, `diagonal` (`FORWARD`, `BACKWARD`, `ALTERNATING`), `flat_normals` | Centered in `XZ`; columns advance `+X` (left-to-right), rows advance `−Z` (`z = (0.5*(rows-1) - j) * spacing_z`), `y = samples[idx] * height_scale`; smooth normals share vertices, `flat_normals = true` splits triangle corners | 1 (`SULFUR_PRIMITIVE_ELEVATION`) |

Use `sulfur_primitive_disk_xy` for an XY-plane disk. For swept profiles,
use `sulfur_primitive_extrusion` with a 2D cross-section, 3D spine,
optional per-spine scales and rotations, cap flags and resource limits.

### NURBS curves and surfaces

Use `sulfur_nurbs_curve_evaluate_f64` and
`sulfur_nurbs_surface_evaluate_f64` for FP64 positions and derivatives.
The corresponding `_many_f64` functions accept bounded batches. Use
`sulfur_nurbs_curve_tessellate`, `sulfur_nurbs_surface_tessellate`, and
`sulfur_nurbs_trimmed_surface_tessellate` for owned primitive meshes.
Trim contours are in surface parameter space. Set tessellation limits for
asset-provided geometry and free results with `sulfur_primitive_mesh_destroy`.

## 2. Validation Limits, Vertex Attributes, and Ownership

- **Dimension limits**: Nonzero linear/radial dimensions must be finite and within `[1e-12f, 1e12f]`.
- **Segment limits**: Every segment/row/column parameter has an upper bound of **`65535`** (`<= 65535U`), and total vertices/indices must fit within `uint32_t`. Out-of-range dimensions/segments return `SULFUR_STATUS_INVALID_ARGUMENT` (or `SULFUR_STATUS_INVALID_RANGE` on count overflow).
- **Generated attributes (`sulfur_primitive_options`)**:
  - `positions` (`sulfur_vec3f *`), `normals` (`sulfur_vec3f *`), `texcoords` (`sulfur_vec2f *`), `indices` (`uint32_t *`), and `geometry.bounds` (`sulfur_mesh_bounds`) are **always** populated.
  - Pass `options == NULL` for no vertex colors and no tangents.
  - Set `options->vertex_colors = true` with `options->color` in `[0, 1]^4` to allocate and fill `colors` (`sulfur_vec4f *`). On `elevation_grid`, supplying `desc->colors != NULL` overrides per-sample colors.
  - Set `options->tangents = true` to compute orthonormal `tangents` (`sulfur_vec4f *`, XYZ tangent direction + `±1.0f` bitangent handedness in `w`).
- **Ownership & In-Place Editing**:
  - `sulfur_primitive_mesh` owns its `positions`, `normals`, `texcoords`, `colors`, `tangents`, `indices`, and `sections` arrays.
  - Read via `mesh->geometry` (`sulfur_geometry_view`) or mutate via `mesh->positions` / `mesh->vertices`. *(Never access `mesh->asset`—that obsolete field was replaced by `mesh->geometry`.)*
  - If you modify `mesh->positions`, call `sulfur_primitive_mesh_update_bounds(mesh)` to refresh `mesh->geometry.bounds`.
  - Release with `sulfur_primitive_mesh_destroy(mesh)`.

## 3. Bridging `sulfur_primitive_mesh` to Graphics and Scene

`sulfur_primitive_mesh` has no material or image dependencies (keeping `//:sulfur_math_native` pure). For a direct Graphics upload call `sulfur_graphics_mesh_create_from_primitive(gfx_ctx, prim, &gpu_mesh)`. To attach materials first or share an asset with Scene, convert it with `sulfur_mesh_asset_from_primitive` (`<sulfur/mesh.h>`, `//:sulfur_mesh`):

```c
sulfur_primitive_mesh *prim = NULL;
sulfur_primitive_torus(1.0f, 0.35f, 48U, 24U, NULL, &prim);

sulfur_mesh_section sections[1]; /* Must have capacity >= prim->section_count (up to 6 for box) */
sulfur_mesh_asset asset;
sulfur_mesh_asset_from_primitive(prim, sections, 1U, &asset);

/* Optional: attach neutral material(s) before uploading or adding to Scene */
sulfur_mesh_material mat = sulfur_mesh_material_default(SULFUR_SHADING_PBR);
sections[0].material = 0U;
asset.materials = &mat;
asset.material_count = 1U;

/* Upload to GPU: */
sulfur_graphics_mesh *gpu_mesh = NULL;
sulfur_graphics_mesh_create(gfx_ctx, &asset, &gpu_mesh);
sulfur_primitive_mesh_destroy(prim); /* Safe once static GPU upload finishes! */
```

- **Borrowing rule**: `sulfur_mesh_asset_from_primitive` **borrows** `prim`'s vertex/index arrays and the caller's `sections` buffer (initializing each `sections[i].material = UINT32_MAX`).
  - If uploading to a static `sulfur_graphics_mesh`, you can destroy `prim` right after `sulfur_graphics_mesh_create`.
  - If registering `asset` in a `sulfur_scene` (`sulfur_scene_add_mesh`), either keep `prim` and `sections` alive for the lifetime of the scene/renderer, or create a standalone CPU copy via `sulfur_mesh_copy(&asset, NULL, NULL, &owned_mesh)`.

See `examples/math/primitives.c` and `examples/graphics/geometry_meshes.c`.
