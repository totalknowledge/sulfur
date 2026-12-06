# Animation and Deformation

**Headers**: `<sulfur/animation.h>` (CPU animation, binding, palettes, CPU deformation), `<sulfur/graphics_mesh.h>` (GPU/CPU `sulfur_graphics_mesh_deformer`)
**Bazel Targets**: `//:sulfur_animation` (CPU-only: depends on `//:sulfur_scene` + `//:sulfur_math_native` with **zero** Vulkan or Runtime dependencies); add `//:sulfur_graphics_mesh` or `//:sulfur_graphics_scene` for GPU deformation and rendering.

For imported scene documents use the [generic Scene runtime](scene.md#load-and-run-a-scene-document) to advance independent animation clips and authored behavior. Use the clip, binding and sampling operations below when the application controls evaluation or constructs animations.

## 1. Clips, Tracks, Scopes, and Interpolation (`<sulfur/animation.h>`)

- **`sulfur_animation_clip`**: `{ name, start, end, tracks, track_count }` (stored in `sulfur_scene_asset.clips[]` on imported FBX scenes, or caller-authored in C).
- **`sulfur_animation_track`**:
  - `target` (`sulfur_animation_target`): `SULFUR_ANIMATION_TRANSLATION` (`xyz`), `SULFUR_ANIMATION_ROTATION` (quaternion `xyzw`), `SULFUR_ANIMATION_SCALE` (`xyz`), `SULFUR_ANIMATION_MORPH` (`channel` = morph index, scalar `x`), or `SULFUR_ANIMATION_SCALAR` (application/appearance scalar or vector track).
  - `scope` (`sulfur_animation_target_scope`):
    - `SULFUR_ANIMATION_OCCURRENCE` *(default)* — `track.index` targets an occurrence slot (or mapped slot via `sample.node_mapping`).
    - `SULFUR_ANIMATION_DEFINITION` — `track.index` targets a shared definition (or mapped ID via `sample.definition_mapping`), animating **all** non-overridden occurrences of that definition in one pass!
  - `keys[]` (`sulfur_animation_key`): `{ double time, sulfur_vec4f value, incoming, outgoing, interpolation }` where `interpolation` is:
    - `SULFUR_ANIMATION_LINEAR` — linear for vectors/scalars; shortest-path spherical linear interpolation (SLERP) for `SULFUR_ANIMATION_ROTATION`.
    - `SULFUR_ANIMATION_STEP` — holds previous key value until next timestamp.
    - `SULFUR_ANIMATION_CUBIC` — cubic Hermite spline using `incoming`/`outgoing` tangents for vector/scalar tracks.
- **Direct Track Sampling**: `sulfur_animation_track_sample(track, time, &vec4f_out)` samples any track at absolute `time` without modifying a scene.

## 2. Playback, Sampling, Blending, and External Clip Binding

Animation requires **no** `sulfur_runtime`—applications own elapsed `double` seconds and per-instance `sulfur_animation_playback { time, speed, loop, paused }` structs:

1. **Advance Playback**: `sulfur_animation_playback_advance(clip, elapsed_seconds, &playback)` (supports positive, zero, and negative `speed`, looping or clamping to `[clip->start, clip->end]`).
   For an animated image, set the clip duration from the decoded cycle and loop count. Pass playback time in milliseconds to `sulfur_image_animation_frame_at` and upload changed frames with `sulfur_graphics_texture_update_image_frame`.
2. **Bind External Clips (Optional)**: When applying a clip loaded from a separate file (e.g., `examples/graphics/fbx_motion.fbx`) onto a target `sulfur_scene_asset`:
   ```c
   uint32_t *mapping = calloc(motion_asset->node_count, sizeof(*mapping));
   sulfur_animation_binding_diagnostic diag;
   sulfur_status st = sulfur_animation_bind_with_diagnostic(
       motion_asset, clip, target_asset, optional_explicit_map,
       mapping, motion_asset->node_count, &diag);
   ```
   Validates node names/paths, hierarchy compatibility, unit scale, coordinate systems, and rest poses (`SULFUR_ANIMATION_BINDING_{NONE,COORDINATES,MISSING_NODE,AMBIGUOUS_NODE,HIERARCHY,REST_POSE,PROPERTY}`).
3. **Apply Single Clip or Crossfade Two Clips**:
   ```c
   sulfur_animation_sample s0 = {.clip = clip_a, .time = pb_a.time,
       .node_mapping = map_a, .mapping_count = map_a_len};
   sulfur_animation_sample s1 = {.clip = clip_b, .time = pb_b.time,
       .node_mapping = map_b, .mapping_count = map_b_len};
   /* Pass second == NULL and blend == 0.0f for a single clip, or blend ∈ [0, 1] to crossfade: */
   sulfur_animation_apply(instance, &s0, &s1, blend_weight);
   sulfur_scene_instance_update(instance); /* Or sulfur_scene_instance_update_at(instance, t) */
   ```
   Multiple `sulfur_scene_instance`s sharing one `sulfur_scene_asset` maintain completely independent poses, morph weights, and playback phases!

### Reusable interpolators

Create an owned `sulfur_animation_interpolator` from key, value and
optional velocity arrays with `sulfur_animation_interpolator_create`.
Modes include linear, rotation, color, normals, spline, SQUAD and easing.
Size the caller-owned float result with
`sulfur_animation_interpolator_output_size`, evaluate a fraction with
`sulfur_animation_interpolator_sample`, and destroy the interpolator
with `sulfur_animation_interpolator_destroy`. X3D uses the shared
interpolation implementation.

### X3D TimeSensor and ROUTE playback

A `sulfur_x3d_runtime` borrows one Scene instance. Step it with deterministic
FP64 simulation time before preparing Graphics. It samples TimeSensors and
uses common Event endpoints for interpolator input/output and Scene property
edits. The native Animation library remains independently callable.

## 3. Coordinate-Aware and Appearance Animation

- **Coordinate Position Interpolation**:
  - Pure math: `sulfur_animation_interpolate_position(coord_sys, policy, first, second, fraction, custom_fn, user, &result)`
  - Scene occurrence/definition: `sulfur_animation_apply_position` / `sulfur_animation_apply_definition_position`
  - Policies (`sulfur_animation_coordinates`): `NATIVE` (component-wise), `CARTESIAN` (chord in embedding space mapped back via `INVERSE`), `PERIODIC` (shortest wrap across periodic angles such as longitude/azimuth `±π`), `SPHERICAL_DIRECTION`, or `CUSTOM` callback.
- **Appearance Property Animation**:
  - `sulfur_animation_apply_appearance(instance, target, index, section, property, track, time)`
  - Targets: `SHARED_LIGHT`, `OCCURRENCE_LIGHT`, `SHARED_MATERIAL`, `OCCURRENCE_MATERIAL`.
  - Properties: `LIGHT_{COLOR,INTENSITY,CONES,ENABLED}`, `MATERIAL_{COLOR,OPACITY,METALLIC,ROUGHNESS,EMISSIVE_INTENSITY,DIFFUSE_UV_OFFSET,DIFFUSE_UV_SCALE}`.

## 4. Skeletal Skinning, Morph Targets, and CPU vs Vulkan Deformation

- **Evaluation Order**: Morph target deltas (`sulfur_morph_sample` — progressive/in-between shape weights on `sulfur_scene_morph`) are applied **first**, followed by linear blend skinning (`sulfur_scene_skin`).
- **Definition-Scoped Skins**: Native skins with `skin->joints_are_definitions == true` resolve each joint definition within the nearest enclosing occurrence subtree (allowing shared rigged sub-assemblies!). Imported FBX skins bind occurrence indices directly.
- **Headless CPU Skinning & Deformation (`<sulfur/animation.h>`)**:
  - `sulfur_scene_skin_palette(instance, node, pos_mats, normal_mats, capacity)` — computes joint skinning matrices after `sulfur_scene_instance_update*`.
  - `sulfur_scene_deform_cpu(instance, node, out_pos, out_norm, out_tan, vertex_capacity)` — writes deformed vertices into caller-owned CPU arrays without Vulkan.
- **Graphics Mesh Deformer (`<sulfur/graphics_mesh.h>`, `//:sulfur_graphics_mesh`)**:
  - Create **one deformer per deformed occurrence**: `sulfur_graphics_mesh_deformer_create(base_gpu_mesh, scene_mesh, gpu_vertex_threshold, &deformer)`. (`gpu_vertex_threshold == 0` uses defaults: **8,192** vertices on hardware GPUs, **65,536** vertices on CPU Vulkan drivers like lavapipe; graphics-only queues without compute fall back to CPU automatically.)
  - After `sulfur_scene_instance_update*` (and **outside** any active frame or retained pane using that deformer!), call `sulfur_graphics_mesh_deformer_update(deformer, instance, node, SULFUR_DEFORMATION_{AUTO,CPU,VULKAN}, optional_timing)`.
  - Pass `.deformer = deformer` in `sulfur_graphics_mesh_draw` (or let `sulfur_graphics_scene_renderer_prepare(renderer, policy)` manage per-occurrence deformers automatically!).
  - Destroy deformers **before** destroying their base `sulfur_graphics_mesh`.

## 5. Documented Limitations

- **Unsupported**: Full skeleton retargeting across mismatched proportions/hierarchies, N-way additive/masked animation layering (beyond 2-clip crossfade in `sulfur_animation_apply`), dual-quaternion skinning and arbitrary reflection-based C struct property animation.

See `examples/graphics/fbx.c` and `examples/graphics/shared_occurrences.c` (`shared_animation`).

### Animated bounds and joint-space displacements

`sulfur_scene_deformed_bounds` and `sulfur_scene_deformed_visible_bounds`
evaluate current positions on the CPU for spatial queries. Normal morphs are
applied before linear skinning. Joint-space position morphs use the current
joint transform and apply after skinning. Scene instance morph position edits
do not change the shared asset. The Graphics Scene renderer uses current
deformed geometry when recording shadow casters.
