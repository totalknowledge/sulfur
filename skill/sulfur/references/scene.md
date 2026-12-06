# Scene Management

**Header**: `<sulfur/scene.h>`
**Build** — `//:sulfur_scene` for native hierarchy, or SDK `sulfur-scene`. The Bazel Scene target operates without Vulkan, Graphics, Animation, Windowing or an importer.

## Load and run a scene document

Use `<sulfur/format/scene_document.h>` and `//:sulfur_format_scene_document` or SDK `sulfur-format-scene`. X3D, glTF, GLB, OBJ and FBX share this interface. For X3D, add `//:sulfur_format_x3d_static_scene` in Bazel, install the discoverable `sulfur-format-x3d` shared package, or link that package for a static SDK. X3D Inline uses generic scene dispatch for nested resources. GLB loading works with only the generic scene package and its dependencies.

```c
#include <sulfur/format/scene_document.h>

sulfur_status evaluate_scene(const char *location, double seconds, float aspect)
{
    sulfur_scene_document *document = NULL;
    sulfur_scene_instance *instance = NULL;
    sulfur_scene_document_runtime *runtime = NULL;
    sulfur_status status = sulfur_scene_load(location, &document);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_document_instance_create(document, &instance);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_document_runtime_create(document, instance, NULL, &runtime);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_document_runtime_step(runtime, seconds, aspect);
    }
    sulfur_scene_document_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_document_destroy(document);
    return status;
}
```

Keep the document alive through any instances, runtimes and renderers. In an application retain them across ticks and pass nondecreasing seconds on the same clock as input and the configured start time. Destroy the renderer and runtime before the instance. Use `sulfur_scene_document_load_location` for diagnostics or optional adapter and resolver settings. A byte load takes the source and optional configuration and diagnostic outputs through `sulfur_scene_document_load_memory`. Inspect document info for authored viewpoints and animations and retrieve recovered composition errors with `sulfur_scene_document_get_diagnostic`.

- **Viewpoints and input.** Instance creation applies initial bindings and uses the first authored camera when needed. It provides a framed viewpoint for a camera-less scene using visible bounds. Use `sulfur_scene_document_runtime_select_viewpoint` for authored viewpoints and the runtime's pointer, key and cancel input operations for behavior. Respect capture and consumption when deciding whether host navigation should also handle input.
- **Simultaneous clips.** Use `sulfur_scene_document_runtime_set_animation(runtime, index, &playback, weight)` for each clip. A null playback pointer uses the defaults. Query or stop a clip by index with `sulfur_scene_document_runtime_get_animation` or `sulfur_scene_document_runtime_stop_animation`. Each clip has its own clock, speed, pause and loop settings. Weights blend per property, so disjoint tracks run together at full strength. `sulfur_scene_document_runtime_play_animation` selects a single clip. Passing `SULFUR_SCENE_DOCUMENT_NONE` there stops all clips. Authored X3D routes and sensors execute through the same runtime's step.
- **Find and hide occurrences.** Call `sulfur_scene_instance_find_occurrence(instance, scope, name, &id)` to find the first matching live occurrence in a subtree, including its root. Use `UINT32_MAX` for whole-instance scope and check the status and output before editing. `sulfur_scene_instance_set_hidden(instance, id, true)` hides the occurrence and descendants after Scene updates. Clearing it reveals the evaluated authored or animated visibility.
- **Compose scenes.** Scene converts known child and parent axis conventions at attachment, including handedness. Pass zero scale to `sulfur_scene_instance_replace_subscene` to use the ratio between their units. X3D Inline supplies the document unit ratio. Meshes retain their original coordinates. See [Coordinate systems](coordinate-systems.md) for the underlying Math operations.
- **Scripts and deferred loading.** When scripting is authorized, enable the adapter's `retain_scripts` when loading and supply an appropriate worker path and policy. Pass `sulfur_scene_document_script_permissions` to `sulfur_scene_document_runtime_create_with_script_permissions` to authorize document origins and effective external script origins. The callback receives a null resource for document authorization. Keep callback state alive for the runtime. For deferred loads take and complete them on the runtime thread, run retrieval with `sulfur_scene_document_load_run` on any thread, and cancel or destroy pending work as needed.

Use foundational Scene APIs for application-authored scenes, low-level Animation for custom mixing or editing, and `sulfur_graphics_scene_renderer` for rendering evaluated instances. Access adapter-specific objects via the borrowed `sulfur_scene_document_get_x3d`, `sulfur_scene_document_get_model` or `sulfur_scene_document_runtime_get_x3d` only when inspecting adapter-specific data. See the [generic scene tests](../../../../tests/unit/format/scene_document_test.c) and the [external SDK consumer](../../../../tests/integration/distribution/consumer.c).

## 1. When to Use `sulfur_scene` vs Direct Graphics

- **Direct Graphics is sufficient** (`//:sulfur_graphics`, `//:sulfur_graphics_mesh`) when drawing planar UI/charts, offscreen passes, or a handful of meshes with caller-managed `model`/`view`/`projection` matrices. Never force a scene graph onto simple applications.
- **Use `sulfur_scene`** when managing hierarchical parent-child transforms, shared component definitions instantiated thousands of times (e.g., CAD assemblies, forests, modular buildings, X3D `DEF`/`USE`), per-instance material/visibility/morph overrides, scoped lights, reference frames/mixed coordinate systems, or imported FBX/X3D/model hierarchies.

## 2. Core Concepts: Definitions vs Occurrences vs Instances

1. **Authoring Handle (`sulfur_scene *`)**: Mutable builder created with `sulfur_scene_create(optional_default_coords, &scene)`. Optionally call `sulfur_scene_set_limits(scene, &limits)` *before* adding definitions (defaults: `max_depth = 256`, `max_occurrences = 1,048,576`).
2. **Shared Resources**: Registered on `sulfur_scene` via `sulfur_scene_add_mesh`, `sulfur_scene_add_camera`, `sulfur_scene_add_light`, `sulfur_scene_add_material`, `sulfur_scene_set_environment`, and `sulfur_scene_set_unit_meters`.
3. **Definitions (`uint32_t definition`)**: Reusable authored templates (`sulfur_scene_add_definition`, `sulfur_scene_get_definition`, `sulfur_scene_set_definition`, `sulfur_scene_remove_definition`).
   - Definitions form a **Directed Acyclic Graph (DAG)** via `sulfur_scene_add_definition_child(scene, parent_def, child_def, &edge)` and `sulfur_scene_remove_definition_child`. Duplicate edges between the same pair represent distinct repeated subcomponents (e.g., four wheels sharing one wheel definition).
   - `sulfur_scene_copy_definition(scene, def, copy_descendants, &copy)` creates an independent definition only when independent authored topology/defaults are explicitly desired.
4. **Occurrences (`uint32_t occurrence`)**: Concrete expanded placements in parent-first order (`UINT32_MAX` = root parent or absent resource):
   - `sulfur_scene_instantiate(scene, definition, parent_occurrence, &occurrence)` expands `definition` and its reachable DAG into occurrence slots.
   - Convenience helpers: `sulfur_scene_add_node` (creates a definition + 1st root occurrence), `sulfur_scene_add_occurrence` (reuses a Scene-owned `const sulfur_scene_node *` definition pointer or copies an external struct into a new definition).
   - Removing an occurrence (`sulfur_scene_remove_occurrence`) removes its subtree; removing a referenced definition returns `SULFUR_STATUS_RESOURCE_BUSY`. IDs and occurrence slots are **never recycled**—test liveness with `sulfur_scene_occurrence_exists(asset, occ)` and iterate via `sulfur_scene_next_occurrence` / `sulfur_scene_next_child` (starting from `UINT32_MAX`).
5. **Asset Sealing (`const sulfur_scene_asset *`)**:
   - Calling `sulfur_scene_get_asset(scene)` **seals** the structural topology! After sealing, structural authoring mutations (`add_definition`, `add_definition_child`, `instantiate`, `remove_occurrence`, etc.) are rejected.
6. **Scene Instances (`sulfur_scene_instance *`)**:
   - Created with `sulfur_scene_instance_create(asset, &instance)`. Multiple independent `sulfur_scene_instance` objects can evaluate different poses, placements, visibility, and material overrides simultaneously over one shared `sulfur_scene_asset`!
   - On an instance, reparenting is allowed only to an existing **preceding** occurrence (`parent < node`) within `max_depth` via `sulfur_scene_instance_set_parent(instance, node, parent)` so parent-first topological order is preserved.

## 3. Native vs Imported Asset Ownership

This distinction is critical for avoiding use-after-free bugs:

- **Native `sulfur_scene` assets (`asset->native_scene != NULL`)**:
  - Each `sulfur_scene_instance` **reference-counts** the underlying native `sulfur_scene`! Calling `sulfur_scene_destroy(scene)` after `sulfur_scene_instance_create` is safe—the sealed asset stays alive until both `scene` and all `sulfur_scene_instance`s using it are destroyed.
  - *However*, external pointers passed into `sulfur_scene`—mesh vertex/index arrays, `sulfur_image *`, `sulfur_coordinate_system *`, `sulfur_reference_frame *`, `sulfur_environment_source *`—are **borrowed** and must outlive all instances/renderers!
- **Imported / Caller-Flat assets (`asset->native_scene == NULL`, e.g., `sulfur_fbx`, `sulfur_model`, `sulfur_x3d`)**:
  - `sulfur_scene_asset` is **borrowed** from the importer handle! You **must** destroy all `sulfur_graphics_scene_renderer`s and `sulfur_scene_instance`s **before** calling `sulfur_fbx_destroy`, `sulfur_model_destroy`, or `sulfur_x3d_destroy`!

## 4. State Precedence Hierarchy

On a `sulfur_scene_instance`, every property resolves in strict 4-tier order (lowest to highest priority), followed by hierarchical parent composition:

1. **Authored Asset Defaults** (`sulfur_scene_node` / `sulfur_scene_asset` tables)
2. **Instance-Wide Definition Overrides** (`sulfur_scene_instance_set_definition_{local,local_f64,placement,visible,material,mesh,associations,morph}` and `sulfur_scene_instance_set_shared_material` / `sulfur_scene_instance_set_light`) — updates *every* occurrence of that definition/resource on this instance unless overridden below!
3. **Explicit Occurrence Overrides** (`sulfur_scene_instance_set_{local,local_f64,placement,visible,material,occurrence_material,occurrence_light,morph}`) — affects only that specific occurrence. Passing `NULL` to `set_occurrence_material` / `set_shared_material` / `set_occurrence_light` / `set_light` restores inheritance; `sulfur_scene_instance_reset(instance)` restores all authored defaults. *(Note: `set_definition_mesh` resets material and morph overrides on occurrences of that definition.)*
4. **Hierarchical Composition** — `sulfur_scene_instance_set_root[_f64]` and ancestor world transforms multiply local transforms (`world = parent_world * local`, `geometry_world = world * node.geometry_to_node`), and effective visibility (`sulfur_scene_instance_get_visible`) is `false` if any ancestor is hidden.

## 5. Dirty-State Evaluation, Bounds, Lights, and Cameras

- **Incremental Evaluation**:
  - Call `sulfur_scene_instance_update(instance)` (time `0.0`) or `sulfur_scene_instance_update_at(instance, time)` after edits.
  - Scene tracks each subtree's last descendant so sparse edits only re-evaluate dirty subtrees (`sulfur_scene_instance_updated_nodes(instance)` reports evaluated node count; unchanged frame-free scenes exit in ~nanoseconds).
  - Track revisions via `sulfur_scene_instance_revision` (transforms/visibility), `sulfur_scene_instance_material_revision`, and `sulfur_scene_instance_lighting_revision`.
- **FP32 vs FP64 Transforms & Bounds**:
  - Pure Cartesian scenes run in fast FP32 (`sulfur_scene_instance_get_node`); enabling any `sulfur_scene_placement`, `sulfur_reference_frame`, or `*_f64` setter promotes the instance to authoritative FP64 (`sulfur_scene_instance_get_world_f64`, camera-relative `sulfur_scene_instance_get_render_transform`).
  - Query world AABBs after evaluation: per-occurrence `sulfur_scene_instance_get_bounds(instance, occ, &aabbd)` or whole-scene `sulfur_scene_instance_visible_bounds(instance, &aabbd, &found)`.
- **Cameras, Scoped Lights & Environments**:
  - Cameras (`sulfur_scene_camera`): local forward is `−Z` and up is `+Y` by default (configurable via `forward`/`up`, `orthographic` vs `vertical_fov`, `minimum_fov`). Prepare view/projection via `sulfur_graphics_scene_camera_prepare` (`graphics_scene.h`).
  - Lights (`sulfur_scene_light`): `scope` can be `SULFUR_SCENE_LIGHT_GLOBAL`, `SULFUR_SCENE_LIGHT_PARENT_SUBTREE` (illuminates only the light parent's subtree), or `SULFUR_SCENE_LIGHT_OBJECT` (`scope_occurrence`). Query filtered lights via `sulfur_scene_instance_get_occurrence_light(instance, light_occ, recipient, &light)` or Graphics bridge `sulfur_graphics_scene_lights[_update]`.
  - Memory diagnostics: `sulfur_scene_instance_get_stats(instance, &stats)`.

See `examples/scene/shared_hierarchy.c` and `examples/graphics/shared_occurrences.c`.


## Runtime route property edits

X3D routes apply mutations to the borrowing Scene instance. Shared definition
edits update all applicable occurrences. Use
`sulfur_scene_instance_set_mesh_attributes` to replace positions or normals
without changing topology. The Scene copies these arrays and exposes a
mesh-specific revision. Prepare the Graphics Scene renderer after evaluating
the scene. It uploads changed vertex data while retaining index and texture
resources. Wait for the previous target submission if an affected vertex
buffer is still in use.

## Camera, navigation and spatial queries

Resolve a camera through `sulfur_scene_instance_camera_pose` and evaluate
camera-dependent state with `sulfur_scene_instance_evaluate_camera_at`.
Use `sulfur_scene_instance_bind_viewpoint` and
`sulfur_scene_instance_advance_camera` for transitions. Scene also resolves
bound navigation, background and fog through
`sulfur_scene_instance_navigation`, `sulfur_scene_instance_background`
and `sulfur_scene_instance_fog`.

Convert logical viewport coordinates to a ray with
`sulfur_scene_camera_pointer_ray`. Use `sulfur_scene_instance_pick` for
occurrence hits and optional caller-supplied deformation, or
`sulfur_scene_instance_ray_cast` for ray queries with a navigation collision
mode. Use the existing `sulfur_scene_camera_navigate_hit` and
`sulfur_scene_drag_begin` / `sulfur_scene_drag_move` helpers for camera
and sensor interaction.
