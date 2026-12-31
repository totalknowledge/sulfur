# Graphics, Scenes, Materials, Animation, Visuals, and Windows

Vulkan is Sulfur's **sole** rendering backend. Prefer the highest-level rendering surface that fits: `sulfur_scene_document` + `sulfur_graphics_scene_renderer` for 3D scenes, `sulfur_visual` + `sulfur_graphics_draw_visual` for 2D raster/SVG artwork, and `sulfur_window` / `sulfur_pane` for native presentation.

## Targets, Packages, and Headers

| Capability | Bazel Target | SDK Package | Public Headers |
| --- | --- | --- | --- |
| Unified Scene Loader (glTF/GLB/FBX/OBJ + X3D plugin) | `//:sulfur_format_scene_document` (+ `//:sulfur_format_x3d_static_scene` for X3D) | `sulfur-format-scene` (+ `sulfur-format-x3d`) | `<sulfur/format/scene_document.h>` |
| Native Scene, Mesh, Appearance, Animation, Text (headless) | `//:sulfur_scene`, `//:sulfur_mesh`, `//:sulfur_appearance`, `//:sulfur_animation`, `//:sulfur_text` | `sulfur-scene` | `<sulfur/scene.h>`, `<sulfur/mesh.h>`, `<sulfur/appearance.h>`, `<sulfur/animation.h>`, `<sulfur/text.h>` |
| Visual Loading (PNG/JPEG/WebP/BMP/PGM/PPM/HDR/KTX2/SVG, headless) | `//:sulfur_format_visual` (`//:sulfur_format_image`, `//:sulfur_format_svg`) | `sulfur-format-svg`, `sulfur-format-image` | `<sulfur/format.h>`, `<sulfur/format/image.h>`, `<sulfur/format/svg.h>` |
| Format-Independent Scene Renderer & Mesh Bridge | `//:sulfur_graphics_scene`, `//:sulfur_graphics_mesh` | `sulfur-graphics` | `<sulfur/graphics_scene.h>`, `<sulfur/graphics_mesh.h>` |
| Direct 2D/3D Vulkan Graphics & SVG Rendering | `//:sulfur_graphics`, `//:sulfur_graphics_visual` (`//:sulfur_graphics_svg`) | `sulfur-graphics`, `sulfur-graphics-svg` | `<sulfur/graphics.h>`, `<sulfur/graphics_svg.h>` |
| Virtual Panes & Layout (windowless) / Wayland Windows | `//:sulfur_pane` / `//:sulfur_window` | `sulfur-pane` / `sulfur-window` | `<sulfur/window.h>` |

> **Critical Graphics Initialization Rule**: `sulfur_graphics_context` selects its Vulkan physical/logical device lazily on the **first target** creation (`sulfur_window_create`, `sulfur_graphics_offscreen_target_create[_hdr]`, or `sulfur_pane_create_virtual`). Always create at least one target before creating geometries, textures, meshes, environments, shaders, or querying native handles.

## 1. High-Level Workflows First

### A. Load, Animate, and Render Any 3D Scene
Use `<sulfur/format/scene_document.h>` (`//:sulfur_format_scene_document`) + `<sulfur/graphics_scene.h>` (`//:sulfur_graphics_scene`). X3D, glTF, GLB, OBJ, and FBX share one path:
```c
sulfur_scene_document *doc = NULL;
sulfur_scene_instance *inst = NULL;
sulfur_scene_document_runtime *rt = NULL;
sulfur_graphics_scene_renderer *renderer = NULL;

sulfur_scene_load(location, &doc);                          /* File, HTTP(S), data:, or provider URI */
sulfur_scene_document_instance_create(doc, &inst);          /* Applies initial bindings & default viewpoint */
sulfur_scene_document_runtime_create(doc, inst, NULL, &rt); /* Optional: animations, X3D routes, sensors */
sulfur_graphics_scene_renderer_create(gfx, inst, &renderer);

/* Per frame (BEFORE sulfur_graphics_begin / sulfur_window_frame_begin): */
sulfur_scene_document_runtime_step(rt, seconds, aspect);
sulfur_graphics_scene_renderer_prepare(renderer, SULFUR_DEFORMATION_AUTO);

sulfur_graphics_scene_camera cam;
sulfur_graphics_scene_camera_prepare(inst, cam_occ, aspect, &cam);

/* Inside active target frame: */
sulfur_graphics_scene_draw draw = { .camera = cam, .depth = { .test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK }, .draw_background = true };
sulfur_graphics_scene_renderer_draw(renderer, target, &draw);
```
- **Multiple Clips & Viewpoints**: `sulfur_scene_document_runtime_set_animation(rt, index, &playback, weight)` blends clips concurrently; `sulfur_scene_document_runtime_play_animation` selects one (`SULFUR_SCENE_DOCUMENT_NONE` stops all). Use `sulfur_scene_document_runtime_select_viewpoint` and `sulfur_scene_document_runtime_{pointer,key,input,cancel_input}` for interactive scenes.
- **Diagnostics & Deferred Loads**: Inspect `sulfur_scene_document_get_information` and `sulfur_scene_document_get_diagnostic` (including recovered diagnostics). For async nested loads (e.g., X3D Inline), drain with `sulfur_scene_document_runtime_take_load`, run `sulfur_scene_document_load_run` (or `_submit`) off-thread, and finish with `_complete_load` on the runtime thread.
- **Runtime State Capture/Restore**: `sulfur_scene_state_create(&st)`, `sulfur_scene_document_runtime_capture_state(rt, st)`, `sulfur_scene_state_serialize(st, &bytes, &size)` (bytes owned by `st`); later `sulfur_scene_state_deserialize` + `sulfur_scene_document_runtime_restore_state(rt2, st)` on a runtime from the same document, before its first step. Covers clock, clip playback/weights/pause, time sensors, instance edits (local/placement, visibility, switches, bindables/active viewpoint, morph weights, material/light/camera edits), X3D route-driven node state and script fields, plain-data globals and `sulfur_capture_state` hook results. Restore does not restart clips, replay events or rerun `initialize`; incompatible state returns `INVALID_ARGUMENT` unchanged. Always inspect `sulfur_scene_state_unsupported_count/_unsupported` (mesh/texture/environment edits, live particles, decals, pending loads, loaded Inlines, non-plain script variables). Instance-only: `sulfur_scene_instance_{capture,restore}_state`; call `sulfur_scene_instance_update` afterward for resolved visibility. Adapters/apps add tagged sections via `sulfur_scene_state_{set,get}_section` and `_add_unsupported`.
- **Audio & Physics Bridges**: Attach `sulfur_audio_renderer` via `sulfur_scene_document_runtime_set_audio` (see [audio.md](audio.md)) or bind rigid bodies via `sulfur_scene_physics` (see [math-compute.md](math-compute.md)).

### B. Load and Draw 2D Raster or SVG Artwork
Use `<sulfur/format.h>` + `<sulfur/graphics.h>` (`//:sulfur_graphics_visual`):
- `sulfur_visual_load(location, &visual)` / `sulfur_visual_load_memory(bytes, size, source, &visual)` auto-detects PNG, JPEG, WebP (including animated), BMP, PGM/PPM, Radiance HDR, KTX2 (Basis UASTC/ETC1S), and SVG without requiring Vulkan at load time.
- Draw inside an active frame with `sulfur_graphics_draw_visual(target, visual, x, y, w, h)`. Retain `visual` across frames; destroy with `sulfur_visual_destroy`.
- Use `<sulfur/format/svg.h>` + `<sulfur/graphics_svg.h>` (`sulfur_graphics_draw_svg[_with_font]`, `sulfur_graphics_texture_create_from_svg[_options]`, `sulfur_graphics_svg_{rasterize,hit_test,get_ink_bounds}`) only when inspecting SVG DOM elements, applying CSS (`sulfur_svg_set_stylesheet`), or rendering specific element IDs.

### B2. Draw Charts (`<sulfur/graphics.h>`, `//:sulfur_graphics`)
Use `sulfur_graphics_draw_chart` for line, step, scatter, and bar plots instead of hand-built geometry:
```c
const sulfur_vec2d readings[] = {{6, 0.3}, {9, 3.6}, {12, 6.2}, {15, 4.4}, {18, 0.8}};
const sulfur_graphics_chart_series series = {
    .kind = SULFUR_GRAPHICS_CHART_LINE, /* or _STEP, _SCATTER, _BAR */
    .points = readings, .point_count = 5,
    .color = {0.23f, 0.88f, 0.73f, 1}, .size = 3, /* 0 = 2 (line), 6 (marker), 0.75 (bar width in X units) */
};
const sulfur_graphics_chart chart = {
    .series = &series, .series_count = 1,
    .label_size = 14, .axis_color = {0.7f, 0.8f, 0.9f, 1}, /* label_size 0 = sparkline, no grid */
};
sulfur_status st = sulfur_graphics_draw_chart(target, &chart, x, y, w, h); /* inside an active frame */
```
- All series share linear axes (larger Y toward the top). Leave an axis's min/max pair at zero to auto-fit; explicit increasing limits must contain all data, bar edges, and the zero baseline, else `SULFUR_STATUS_INVALID_RANGE`.
- Steps hold each value to the next X; bars are centered at X from zero; a single line/step sample draws a dot. Inputs are borrowed for the call only; mapping and clip are unchanged. End the frame even on failure.
- Demo: `bazel run //examples/graphics:showcase -- --demo charts` (`examples/graphics/graphics_demo.c` shows multiple series, fixed ranges, and a legend).

### C. Native Wayland Windows and Panes (`<sulfur/window.h>`)
- **Create Window & Borrow Graphics**:
  ```c
  sulfur_window_context *win_ctx = NULL;
  sulfur_window_context_create(&win_ctx);
  sulfur_graphics_context *gfx = NULL;
  sulfur_window_context_get_graphics(win_ctx, &gfx); /* Borrowed! Do NOT destroy gfx */

  sulfur_window_configuration cfg;
  sulfur_window_configuration_default(&cfg); /* 1280x720, resizable, visible, decorated */
  cfg.title = "Sulfur App";
  sulfur_window *win = NULL;
  sulfur_window_create(win_ctx, &cfg, &win);
  ```
- **Event & Input Wiring**: Either poll standalone (`sulfur_window_poll_events` / `sulfur_window_wait_events`) or integrate with Event Loop and Input (`sulfur_window_attach_event_loop`, `sulfur_window_attach_input`; emits `sulfur_window_event_type`: `CONFIGURED`, `CLOSE_REQUESTED`). See [events-loop-time.md](events-loop-time.md) and [input.md](input.md).
- **Frame Loop**: `sulfur_window_frame_begin(win, &target)` -> draw -> `sulfur_window_frame_end(win)` (or `sulfur_window_frame_present(win, &presented)` for event-driven redraws: if `presented == false`, keep redraw pending and process events before retrying). For direct/offscreen frames, `sulfur_graphics_begin(target, width, height, scale)` accepts `float scale` (supporting fractional HiDPI scales).
- **Batched Commands, Compute & Replayable Command Lists**:
  - Submit heterogeneous 2D/3D draw, state, clip, and text calls in one call via `sulfur_graphics_submit_commands(target, commands, count)` (`sulfur_graphics_command` in `<sulfur/graphics.h>`), or heterogeneous meshes via `sulfur_graphics_draw_mesh_batch(target, items, count)` (`<sulfur/graphics_mesh.h>`).
  - Batch resident buffer-only graphics compute dispatches into one Vulkan command buffer submission via `sulfur_graphics_shader_dispatch_compute_batch(gfx, stages, count)` (`sulfur_graphics_compute_stage`, built on `sulfur_compute_submit_batch`).
  - Snapshot an active frame into a reusable `sulfur_graphics_command_list` with `sulfur_graphics_command_list_capture(target, &list)` (retains geometry/shader/texture references; rejects `sulfur_graphics_draw_native` with `SULFUR_STATUS_UNSUPPORTED` and frame-owned/release-pending resources with `SULFUR_STATUS_RESOURCE_BUSY`). Replay across window, virtual-pane, offscreen, and HDR targets with `sulfur_graphics_command_list_replay(target, list)` (or `SULFUR_GRAPHICS_COMMAND_DRAW_COMMAND_LIST`) and destroy with `sulfur_graphics_command_list_destroy(list)`.
- **Presentation Synchronization**: On the Window owner thread, set `sulfur_window_set_presentation_preference(win, preference)` and inspect `sulfur_window_get_presentation_information(win, &info)`. The preferences are `SULFUR_PRESENTATION_VSYNC` (default, queued), `SULFUR_PRESENTATION_LOW_LATENCY` (latest synchronized frame when available), and `SULFUR_PRESENTATION_ALLOW_TEARING` (immediate when available). Sulfur selects a supported mode. The getter reports the requested preference, effective mode, and whether a change is pending. A new preference is applied during presentation and queues a Window configured event for redraw. For a directly owned Graphics surface target, use `sulfur_graphics_target_set_presentation_preference` and `sulfur_graphics_target_get_presentation_information`. The preference governs frame pacing in windowed, maximized, and fullscreen states and across transitions. With Sulfur-drawn decorations, Wayland content is presented on a desynchronized subsurface, and geometry or state changes commit the content and the frame together. Offscreen targets have no presentation mode. Set the application frame-rate cap through [Runtime](events-loop-time.md).
- **Logical vs Framebuffer Size**: Query `sulfur_window_get_information(win, &info)`. Use `logical_width`/`logical_height` for pane bounds, orthographic projections, and input coordinates; `framebuffer_width`/`framebuffer_height` track `logical * display_scale`.
- **Runtime Sizing**: Call `sulfur_window_request_size(win, width, height)` between frames with positive logical content dimensions within the configured limits. The most recent request applies in ordinary windowed state, including when user resizing is disabled. Read the last request with `sulfur_window_get_requested_information`; react to effective sizes through `SULFUR_WINDOW_CONFIGURED` and `sulfur_window_get_information`.
- **Display Discovery and Fullscreen**: Enumerate the context's current outputs with `sulfur_window_display_count` and `sulfur_window_get_display`. Each copied `sulfur_window_display_information` includes a context-local ID, advertised name and description, current mode dimensions in pixels, refresh in millihertz, and integer scale. Poll window events to observe changes. Indices can shift, and IDs expire when the associated output disconnects. Set a preference with `sulfur_window_set_fullscreen_display(win, id)`, then use the existing fullscreen toggle. Zero or a disconnected preference delegates output selection to the compositor. The compositor controls placement and physical modes.
- **Panes (`sulfur_pane`)**:
  - Default pane: `sulfur_window_get_default_pane(win, &pane)` (owned by window; **never** destroy it).
  - Additional panes (`sulfur_pane_create`): direct immediate, direct retained (`sulfur_pane_frame_reuse`), buffered (`buffered = true`, cached GPU image), or automatic hybrid retention (`sulfur_graphics_set_retention_preference`, `sulfur_pane_set_retention_override`). For a pane that shows a UI context, `sulfur_ui_render_pane` handles reuse in one call (see [ui.md](ui.md)).
  - Virtual windowless panes (`//:sulfur_pane`, no Wayland): `sulfur_pane_create_virtual(gfx, w, h, &vpane)` -> `sulfur_pane_frame_begin`/`end` (or `sulfur_pane_frame_reuse` to keep the last image) -> borrow texture via `sulfur_pane_get_texture(vpane, &tex)`.
  - Pane row/column layout and scrolling are covered in [ui.md](ui.md).
- **Wayland Limits**: No absolute desktop positioning; `sulfur_window_set_visible(win, false)` and `sulfur_window_request_restore(win)` return `SULFUR_STATUS_UNSUPPORTED`; fullscreen/maximized/minimize are compositor-advisory.

## 2. Authoring Native Scenes, Meshes, Appearance, and Animation

### Native Scene Graph (`<sulfur/scene.h>`, `//:sulfur_scene`)
- **Author & Seal**: `sulfur_scene_create(coords, &scene)` -> register shared resources (`add_mesh`, `add_material`, `add_camera`, `add_light`, `set_environment`) -> build definition DAG (`add_definition`, `add_definition_child`, `copy_definition`) -> expand occurrences (`instantiate`) -> seal via `sulfur_scene_get_asset(scene)` (topology becomes immutable).
- **Instances & 4-Tier Override Precedence**: `sulfur_scene_instance_create(asset, &inst)`. Overrides resolve as: (1) authored defaults -> (2) instance-wide definition/shared overrides (`set_definition_*`, `set_shared_material`, `set_light`) -> (3) explicit occurrence overrides (`set_local[_f64]`, `set_placement`, `set_visible`, `set_hidden`, `set_occurrence_{material,light}`, `set_morph`) -> (4) hierarchical parent composition.
- **Evaluation & Spatial Queries**: Call `sulfur_scene_instance_update[_at](inst, time)` (sparse dirty-subtree evaluation; promotes to FP64 when placements/frames/`_f64` setters are used). Use `sulfur_scene_instance_get_render_transform(inst, occ, camera_origin, &mat4f)` for large-world precision, `sulfur_scene_instance_find_occurrence`, `sulfur_scene_instance_pick[_viewport]`, `sulfur_scene_instance_ray_cast`, `sulfur_scene_camera_navigate[_hit]`, and `sulfur_scene_drag_{begin,move,end}`.
- **State Inspection**: `sulfur_scene_instance_get_definition_state` reports configured definition values (visibility, switch choice, collision, billboard axis, camera field of view, navigation, fog, background transparency) with `*_overridden` flags. `sulfur_scene_instance_get_occurrence_state` separates the configured `visible`/`hidden`/`collision_enabled` values from the evaluated `effective_visible` and `effective_collision` and reports whether the occurrence is the selected switch child. `get_definition_navigation` returns the navigation description.
- **Subscene Composition**: `sulfur_scene_instance_replace_subscene` converts child/parent axes and units automatically.

### Particles (`<sulfur/scene.h>`, `//:sulfur_scene`)

Create a `sulfur_scene_particle_emitter` on an evaluated Scene instance. Pass an occurrence ID to inherit its transform or `UINT32_MAX` for a free emitter at world identity. Start continuous emission with `sulfur_scene_particle_emitter_start` or produce an immediate burst with `sulfur_scene_particle_emitter_emit`. After evaluating occurrence transforms, call `sulfur_scene_instance_advance_particles` once with the elapsed simulation seconds. Call renderer prepare and draw for each camera or target. These calls only read particle samples. Headless consumers can enumerate emitters and sample their evaluated placement, velocity, age, size, rotation, and linear RGBA through Scene alone.

The emitter copies its configuration, normalized lifetime keys and curves. Size, color, velocity and angular velocity curves take any number of points, each choosing constant, linear, smooth or cubic interpolation for its following segment. Linear and angular damping reduce speed at a constant rate until it reaches zero. `velocity_acceleration` (with `_variation`) changes speed along the current direction of travel in units per second per second, independently of damping: positive values speed particles up, negative values slow them to a stop without reversing them, and stationary particles are unaffected. Damped or curve-driven particles integrate in fixed `step` intervals from birth, so frame timing does not change them. `time_scale`, `burst`, `warmup` and `planar` carry authored emitter timing, start bursts, preprocessing and 2D emission. Scene owns emitters until destruction, retirement or instance destruction. Keep operations on the owning Scene thread. Stop drains the current particles and `sulfur_scene_particle_emitter_clear` removes them immediately. Pause freezes age, motion and continuous emission. Restart clears, restores the seed, and starts continuous emission. Retire stops emission, detaches the emitter at its mount's current placement, and lets the instance release the emitter after its last particle expires. Use `sulfur_scene_instance_particles_pending` to keep on-demand rendering running until effects complete. Removing a mount stops emission and freezes its placement so the existing burst can drain. World-space births retain the sampled occurrence transform from their emission step.

Link `//:sulfur_graphics_scene` for rendering. A presentation uses an existing Scene mesh ID and its authored materials and textures. A billboard with mesh `UINT32_MAX` uses a shared unit quad. Orient custom billboard meshes in the XY plane with the front facing +Z. Set atlas rows and columns to animate each particle by age. Mesh mode can opt into Scene lighting. `align_velocity` turns mesh particles' +Y toward their velocity. World-space particles remain visible when their mount is hidden. The Scene renderer batches and depth-sorts particle draws using existing Graphics instancing, coverage, and depth state. Keep the Scene instance alive through renderer destruction and wait for outstanding target frames before destroying the renderer.

Soft particles: set `presentation.soft_min_distance` / `soft_max_distance` (Scene units, blended coverage) to fade particles near the opaque depth behind them; both zero disables. Direct material draws use `sulfur_graphics_soft_fade` (`soft` in `<sulfur/graphics_mesh.h>` draw parameters).

Run `bazel run //examples/graphics:showcase -- --demo particles` on Wayland. Add `--headless --frames 60` for an offscreen run with framebuffer readback.

### Decals (`<sulfur/scene.h>`, `//:sulfur_scene`)

Create a projected decal with `sulfur_scene_decal_create(instance, occurrence_or_UINT32_MAX, &desc, &decal)` starting from `sulfur_scene_decal_default()`. It projects along its frame's local −Z, as an orthographic box (`width`, `height`, `near_distance`..`far_distance`) or a perspective frustum (width and height at the far distance, positive near). Attached decals compose their frame with the occurrence's evaluated transform. Supply a shared `sulfur_mesh_material` and images (copied); coverage is always blended. `color` multiplies the material and its alpha is the opacity. Angle fade is in radians against the receiver face normal; distance fade is a fraction of the depth range. Receivers are visible triangle meshes whose node layers (`sulfur_scene_instance_set_decal_layers`, default 1) intersect `receiver_include` and miss `receiver_exclude`. `order` sorts overlapping decals; ties draw in creation order. Use `sulfur_scene_decal_configure`, `_set_active` and `_destroy`. Make blob shadows as dark soft decals attached to the caster with its layers excluded — not a separate system.

Scene clips receiver triangles in Math (`sulfur_geometry_clip_triangle_volume`) and rebuilds lazily on decal or instance revision changes (`sulfur_scene_decal_geometry`). The Graphics Scene renderer owns the Vulkan meshes and draws decals after opaque sections and before blended ones, depth tested with no depth write. See the particles showcase (G toggles decals).

### Meshes (`<sulfur/mesh.h>`, `//:sulfur_mesh`)
- **Upload Math Primitives Directly**: `sulfur_graphics_mesh_create_from_primitive(gfx, prim, &gpu_mesh)` (`<sulfur/graphics_mesh.h>`).
- **Custom Authored Meshes**: Build with `sulfur_mesh_builder_{create,append,finish,destroy}` (supports polygon triangulation, welding/deduplication, normal/tangent generation, multiple UV/color attribute sets, and memory limits). Inspect/edit with `sulfur_mesh_view`, `sulfur_mesh_get_edit`, `sulfur_mesh_asset_validate`, `sulfur_mesh_generate_{normals,tangents}`, `sulfur_mesh_transform`.

### Materials, PBR, IBL, Shadows, and HDR (`<sulfur/appearance.h>`, `<sulfur/graphics.h>`)
- **Shading Models (`sulfur_shading_model`)**: `UNLIT`, `LAMBERT`, `TRADITIONAL` (specular/shininess), and `PBR` (metallic-roughness plus `sulfur_pbr_layers`: specular, clearcoat, sheen, anisotropy, transmission/volume/IOR, iridescence, dispersion).
- **Coverage**: `OPAQUE`, `MASKED` (`alpha_cutoff`), `BLENDED` (sorted back-to-front by `sulfur_graphics_scene_renderer` / `sulfur_graphics_draw_mesh`).
- **Lights & Shadows**: `AMBIENT`, `DIRECTIONAL`, `POINT`, `SPOT`, `AREA` (`RECTANGLE`/`DISK`/`SPHERE`), `ENVIRONMENT`; `sulfur_graphics_shadow_atlas_create`, `sulfur_graphics_shadow_{views,pack,render,invalidate}`.
- **Post-Processing** (`sulfur_post_process` in `<sulfur/appearance.h>`): `sulfur_graphics_target_set_post_process(target, &post, lut_or_NULL)` / `_get_post_process`, or `.post_process` / `.grading_lut` in `sulfur_graphics_scene_draw`. Start from `sulfur_post_process_default()` (all disabled). Order: SSAO (`radius`, `intensity`, `bias`, 4–32 `samples`, depth-aware blur; `UNSUPPORTED` without a sampled, copyable depth format) → bloom (`threshold`, `knee`, `intensity`, `spread`, 1–4 `passes`, half resolution) → tone map → contrast, saturation, brightness×`tint` → LUT (RGBA strip N·N × N, 2≤N≤256, mixed by `lut_strength`). Out-of-range values return `INVALID_RANGE`. The target holds a LUT reference (destroy returns `RESOURCE_BUSY`; use `sulfur_graphics_texture_release`). Environment tint: use `sulfur_environment_settings`/ambient light color, or the color-adjustment tint. Demo: `showcase --demo post_processing` (keys 1–4).
- **IBL & HDR**: `sulfur_graphics_environment_create` (`UNIFORM`, `PROCEDURAL`, `PANORAMA`, `CUBEMAP`, `SPHERE`, `BACKDROP`) and `sulfur_graphics_draw_environment`. Render HDR into `sulfur_graphics_offscreen_target_create_hdr` (`RGBA32F`), tone-map (`NONE`, `REINHARD`, `ACES`, `exposure_ev`) with `sulfur_graphics_draw_tone_mapped`, and read back via `sulfur_graphics_target_read_rgba32f` (or `_read_rgba8` on SDR targets).

### Animation & Skinning (`<sulfur/animation.h>`, `//:sulfur_animation`)
- Advance clips with `sulfur_animation_playback_advance`, retarget with `sulfur_animation_bind[_with_diagnostic]`, evaluate with `sulfur_animation_apply` or multi-layer `sulfur_animation_apply_layers` (transforms, morphs, appearance properties, UV transforms).
- Time sensors (`sulfur_time_sensors_{prepare,step,deadline}`), interpolators (`sulfur_animation_interpolator_*`), and skeletal/morph deformation (`sulfur_scene_deform_cpu`, or GPU/auto via `sulfur_graphics_mesh_deformer_{create,update,destroy}` in `<sulfur/graphics_mesh.h>`).

## 3. Low-Level Escape Hatches (`<sulfur/graphics.h>`)

Drop down here only when Scene Renderer / Visual / UI cannot express the draw:
- **Direct 2D Vector, Gradients, Clips, Masks, Filters, Text**:
  - State stack: `sulfur_graphics_{push,pop,discard}_state`, `sulfur_graphics_set_orthographic`, `set_mapping`, `set_clip`, `push_clip_{path,union}` / `pop_clip_path`.
  - Shapes & gradients: `fill_{rect,rounded_rect,ellipse,path}`, `stroke_{line,rect,path}`, `*_gradient` (`LINEAR`/`RADIAL`/`BILINEAR`; bilinear takes exactly 4 stops as corner colors in row order, pad spread, `p0`/`p1` opposite corners), `draw_masked`, `draw_pattern_masked`, `apply_filter` (12 filter ops).
  - Fonts: `sulfur_graphics_get_default_font` (borrowed) or `sulfur_graphics_font_create` (TrueType BMP `glyf`/`loca`), `sulfur_graphics_draw_font_text`. For headless outlines or 3D extruded text meshes, use `<sulfur/text.h>` (`//:sulfur_text`, `sulfur_spatial_text_build`).
  - Text shadows: `sulfur_graphics_draw_text_shadow(target, font or NULL, utf8, x, baseline, size, max_width, alignment, &shadow)` draws before the text; nonzero `blur` renders an offscreen layer at device pixel scale and blurs it with the Gaussian filter.
  - Texture inspection and readback: `sulfur_graphics_texture_get_information` (dimensions, mips, layers, format, encoding, usage, allocated size, revision), `get_read_layout(texture, &region, &layout)` (pixel size, row/slice/layer strides, byte count), `sulfur_graphics_texture_read` (native RGBA8 or RGBA32F bytes, full or region; zero region fields mean the rest of the axis) and `sulfur_graphics_texture_read_image` (straight alpha, optional conversion via `sulfur_image_convert`). Readback needs `SULFUR_GRAPHICS_TEXTURE_USAGE_READBACK` usage, waits for pending compute and target work, and restores the shader-read layout. Render targets report `RESOURCE_BUSY` while their frame is open. Recreate a texture from a capture with `sulfur_graphics_texture_create_from_image`.
  - Direct meshes & instancing: `sulfur_graphics_geometry_create`, `sulfur_graphics_polygon_create`, `sulfur_graphics_sprite_geometry_create*`, `sulfur_graphics_draw[_spatial,_textured,_lit]`, `sulfur_graphics_draw_mesh[_instances]`.
- **Managed SPIR-V Shaders**: `sulfur_graphics_shader_create[_with_buffers]` / `sulfur_graphics_compute_shader_create`, drawn via `sulfur_graphics_draw_{shader,spatial_shader,post_process}`, `sulfur_graphics_shader_dispatch_compute` + `_wait`, or bound per scene occurrence via `sulfur_graphics_scene_renderer_set_occurrence_shader`.
- **Raw Vulkan Interop** (last resort):
  - Borrow Vulkan handles via `sulfur_graphics_get_native(gfx, &native)`, `sulfur_graphics_get_device(gfx, &dev)`, `sulfur_graphics_geometry_get_native`, `sulfur_graphics_texture_get_native`.
  - Record inline inside an active render pass with `sulfur_graphics_draw_native(target, record_cb, user)`. Never begin/end render passes, submit the command buffer, or change attachment layouts inside `record_cb`.

## 4. Frame Ordering, Synchronization, Lifetime & Thread-Safety Rules

- **Strict Pre-Frame Order**: Run virtual/offscreen pane renders, shadow atlas passes (`sulfur_graphics_shadow_render`), scene preparation/deformers (`sulfur_graphics_scene_renderer_prepare`), environment updates, and animated texture uploads **before** opening the receiving target frame. Only one frame may be active on a target at a time.
- **Thread Safety**: `sulfur_graphics_context`, `sulfur_graphics_target`, `sulfur_window_context`, `sulfur_window`, and `sulfur_scene_instance` are externally synchronized (single host thread per context/instance).
- **Synchronization Before Teardown / Reuse**:
  - End active frames (`sulfur_window_frame_end` / `sulfur_graphics_end`) and call `sulfur_pane_invalidate(pane)` on any retained direct pane before checked destruction of geometries, textures, fonts, meshes, or shaders referenced by that frame (otherwise destroy returns `SULFUR_STATUS_RESOURCE_BUSY`).
  - Call `sulfur_graphics_target_wait(target)` after `sulfur_graphics_end` before destroying custom native Vulkan resources or overwriting in-flight dynamic buffers/textures.
  - To drop application ownership of busy geometries/textures safely, use `sulfur_graphics_{geometry,texture}_release`.
- **Strict Destruction Order**:
  1. End active frames, invalidate retained panes, `sulfur_graphics_target_wait` if needed.
  2. Destroy GPU objects (`sulfur_graphics_scene_renderer`, `sulfur_graphics_mesh_deformer`, `sulfur_graphics_mesh`, `sulfur_graphics_environment`, `sulfur_graphics_shader`, `sulfur_graphics_geometry`, `sulfur_graphics_texture`, `sulfur_graphics_font`, custom/virtual `sulfur_pane`, shadow atlases).
  3. Detach Input and Event Loop from Window context; call `sulfur_window_destroy_checked` -> `sulfur_window_context_destroy_checked` (or destroy standalone offscreen targets -> `sulfur_graphics_context_destroy`).
  4. Destroy `sulfur_scene_document_runtime` -> `sulfur_scene_instance` -> `sulfur_scene_document` (or `sulfur_model`/`sulfur_fbx`/`sulfur_x3d`/`sulfur_scene`) and borrowed CPU `sulfur_image` / `sulfur_primitive_mesh` **last**.
