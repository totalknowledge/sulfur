# Mesh Construction and Operations

## 1. Five Distinct Mesh Representations in Sulfur

Keep the five mesh layers straight—never duplicate their responsibilities:

| Representation | Header | Bazel Target | Ownership & Role |
| --- | --- | --- | --- |
| `sulfur_geometry_view` / `sulfur_geometry_vertices` | `<sulfur/math/geometry.h>` | `//:sulfur_math_native` | Device- and material-independent borrowed (`const`) or writable vertex/index/bounds views (`positions`, `normals`, `texcoords`, `colors`, `tangents`, `indices`, `bounds`) |
| `sulfur_primitive_mesh` | `<sulfur/math/geometry.h>` | `//:sulfur_math_native` | CPU-owned procedural primitive (`sulfur_primitive_*`) with surface-tagged `sulfur_primitive_section` ranges (see [primitive-geometry.md](primitive-geometry.md)) |
| `sulfur_mesh_asset` | `<sulfur/mesh.h>` | `//:sulfur_mesh_types` | Neutral **borrowed** CPU view combining `sulfur_geometry_view` with `sulfur_mesh_section[]`, `sulfur_mesh_material[]`, and `sulfur_mesh_image[]` (`UINT32_MAX` = default material or absent image) |
| `sulfur_mesh` / `sulfur_mesh_builder` | `<sulfur/mesh.h>` | `//:sulfur_mesh` | **Owned** CPU mesh object that builds, copies, deduplicates, welds, triangulates, generates normals, validates, and mutates geometry without Vulkan |
| `sulfur_graphics_mesh` | `<sulfur/graphics_mesh.h>` | `//:sulfur_graphics_mesh` | **GPU-owned** Vulkan vertex buffer, index buffer, and shared/unique texture allocations uploaded from a `sulfur_mesh_asset` |

## 2. Batch and Incremental CPU Mesh Construction (`<sulfur/mesh.h>`)

Link `//:sulfur_mesh` (requires **no** Graphics context):

- **Single batch**: `sulfur_mesh_build(&batch, &options, materials, material_count, images, image_count, &mesh)`
- **Multi-batch incremental**:
  1. `sulfur_mesh_builder_create(&options, materials, material_count, images, image_count, &builder)`
  2. `sulfur_mesh_builder_append(builder, &batch)` (repeat for mixed topologies/sections/materials)
  3. `sulfur_mesh_builder_finish(builder, &mesh)` (consumes builder on success; call `sulfur_mesh_builder_destroy(builder)` on abort)
- **Copy an existing `sulfur_mesh_asset`**: `sulfur_mesh_copy(asset, optional_mappings, optional_limits, &mesh)`
- **Inspect & Edit**:
  - `const sulfur_mesh_asset *view = sulfur_mesh_view(mesh);` (borrowed until `sulfur_mesh_destroy(mesh)` or mutating edit)
  - `sulfur_mesh_get_edit(mesh, &edit)` — exposes writable `positions`, `normals`, `texcoords`, `colors`, `tangents`, `indices`, and `sections` pointers (invalidated by vertex-count-changing operations).
  - `sulfur_mesh_get_memory(mesh, &mem)` — reports `retained_bytes` and `peak_temporary_bytes`.
  - **Ownership**: `sulfur_mesh` owns its vertex/index/section/material arrays and copies section `object`/`group` and material `name`/map `path` strings. However, `const sulfur_image *` pointers inside `sulfur_mesh_image` are **borrowed** and must outlive any CPU or GPU upload consumer that reads them!

### Input Topologies and Independently Indexed Attributes
- `sulfur_mesh_input_topology`: `TRIANGLES`, `TRIANGLE_STRIP`, `TRIANGLE_FAN`, `POLYGONS` (uses `polygon_sizes[0..polygon_count-1]`), `LINES`, `LINE_STRIP`, `LINE_LOOP`, `POINTS`.
- Each `sulfur_mesh_attribute` (`positions`, `normals`, `texcoords`, `colors`, `tangents`) accepts `data`, `byte_count`, optional `stride` and `offset`, `count`, `rate` (`SULFUR_MESH_ATTRIBUTE_{VERTEX,CORNER,FACE,CONSTANT}`), and optional independent `indices` (`UINT32_MAX` = absent optional attribute on a corner).
- Polygon triangulation projects planar faces onto their dominant axis (`sulfur_polygon_triangulate_3d_f32` in `math/geometry.h`), preserving winding and rejecting self-intersections, collinear/duplicate corners, and nonplanar faces (`> 1e-5` of face extent).
- `sulfur_mesh_limits` bounds `max_source_vertices`, `max_vertices`, `max_indices`, `max_polygon_size`, `max_sections`, `max_temporary_bytes`, `max_retained_bytes`, and `max_work` (`0` selects defaults).

## 3. Vertex Consolidation, Normals, Smoothing, and Vertex Identity

### Deduplication and Welding (`sulfur_mesh_deduplication`)
- `SULFUR_MESH_DEDUP_EXACT` *(builder default)* — Deterministic hash consolidation of identical attribute tuples.
- `SULFUR_MESH_DEDUP_NONE` — Expands every corner without merging.
- `SULFUR_MESH_DEDUP_SOURCE` — Preserves distinct source vertex identities (requires `retain_attribute_origins = true` if re-applied to an already built `sulfur_mesh`).
- `SULFUR_MESH_DEDUP_WELD` — Merges compatible vertices within Euclidean `weld_tolerance`, keeping the first encountered position.

### Surface Normals, Smoothing Groups, and Crease Angles
- Modes (`sulfur_mesh_normal_mode`): `KEEP`, `MISSING_FLAT`, `MISSING_SMOOTH`, `RECALCULATE_FLAT`, `RECALCULATE_SMOOTH`.
- Underlying Math API (`<sulfur/math/geometry.h>`, `//:sulfur_math_native`):
  - `sulfur_face_area_f32` / `sulfur_face_normal_f32`
  - `sulfur_surface_normals_generate(&desc, &normals)` / `sulfur_surface_normals_destroy(&normals)`
- Area-weighted smooth normals accumulate across consistently wound shared edges within `crease_radians` (`double`, in radians).
- `smoothing_groups`: Group `0` separates adjacent faces (flat); nonzero matching groups smooth together (matching Wavefront OBJ `s` rules). Nonmanifold or inconsistently wound edges split automatically.
- Setting `preserve_position_ids = true` (or supplying `position_sources[i].position` / `desc.position_ids`) preserves geometric connectivity across UV or color seams so normals do not crack along texture seams!

### Source Remapping, Skinning, and Morph Associations
- Supply `batch.position_sources` (`sulfur_mesh_vertex_source`: `position`, `control_point`, `skin`, `morph`, `boundary`) before construction so unified rendering vertices retain exact correspondence to caller-owned skeletal skin weights and morph target deltas!
- Retrieve post-build correspondence via `sulfur_mesh_get_mappings(mesh, &mappings)` (`vertices`, `corners` -> `{batch, corner, face}`, `section_identities`, `attribute_origins`, `normal_domains`).

### Which Operations Preserve vs Change Vertex Identity?

| Operation | Vertex Count / Identity | Remapping Output |
| --- | --- | --- |
| `sulfur_mesh_recalculate_bounds` / `sulfur_mesh_asset_recalculate_bounds` | **Preserved** | None |
| `sulfur_mesh_transform(mesh, mat4f)` | **Preserved** (note: negative-determinant/reflected matrices automatically reverse triangle winding and flip tangent `w` handedness!) | None |
| `sulfur_mesh_reverse_winding(mesh)` | **Preserved** (reorders triangle indices & negates normals/tangent handedness) | None |
| `sulfur_mesh_combine_sections(mesh)` | **Preserved** (reorders/merges compatible sections) | None |
| `sulfur_mesh_generate_normals(..., &new_to_old)` | **May split vertices** along sharp creases/smoothing boundaries | Optional caller-owned `uint32_t *new_to_old` (`free()` when done) |
| `sulfur_mesh_remove_unreferenced(mesh, &old_to_new)` | **Compacts vertices** (`UINT32_MAX` for removed) | Optional caller-owned `uint32_t *old_to_new` (`free()` when done) |
| `sulfur_mesh_deduplicate(mesh, policy, tol, &old_to_new)` | **Merges vertices** | Optional caller-owned `uint32_t *old_to_new` (`free()` when done) |
| `sulfur_mesh_remap_vertices(mesh, new_to_old, count)` | **Reorders/subsets** explicitly | Uses caller-supplied `new_to_old` |

## 4. Validation and Quality Checks

Call `sulfur_mesh_asset_validate(asset, &validation, &quality)`:
- Checks index ranges, finite attributes, section bounds (`sulfur_mesh_section_valid`), material/image references, optional `SULFUR_MESH_CHECK_BOUNDS`, and optional `SULFUR_MESH_CHECK_GEOMETRY`.
- Populates `sulfur_mesh_quality`: `degenerate_triangles`, `unreferenced_vertices`, `duplicate_vertices`, `inconsistent_edges`, `nonmanifold_edges`, `boundary_edges`.

For Math primitives without custom material associations use `sulfur_graphics_mesh_create_from_primitive`.

## 5. Uploading CPU Meshes to Vulkan Graphics (`<sulfur/graphics_mesh.h>`)

1. Obtain a `const sulfur_mesh_asset *` (from `sulfur_mesh_view(mesh)`, `sulfur_obj_get_mesh(obj)`, `sulfur_fbx_get_scene(fbx)->meshes[i].geometry`, `sulfur_mesh_asset_from_primitive(...)`, or caller-populated arrays).
2. Ensure a window or offscreen target has selected the device on `sulfur_graphics_context`.
3. Call `sulfur_graphics_mesh_create(gfx_ctx, asset, &gpu_mesh)` (link `//:sulfur_graphics_mesh`).
4. **CPU lifetime after upload**: For static meshes, `sulfur_graphics_mesh_create` copies vertex/index buffers and uploads distinct `sulfur_image` textures synchronously—you may call `sulfur_mesh_destroy(mesh)` immediately after `sulfur_graphics_mesh_create` returns! *(Exception: if using `sulfur_graphics_mesh_deformer` or `sulfur_graphics_scene_renderer`, keep the `sulfur_scene_asset` and its CPU mesh/image resources alive for the deformer/renderer's lifetime.)*
5. Draw inside an active frame with `sulfur_graphics_draw_mesh` or `sulfur_graphics_draw_scene_mesh`, and destroy with `sulfur_graphics_mesh_destroy` after active frames finish and retained panes are invalidated.
