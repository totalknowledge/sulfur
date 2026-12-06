# Application Recipes and Compilable Examples Index

Use the examples under `examples/` to verify existing behavior. The
[Sulfur Architectural Contract](../../../../README.md#architectural-contract)
governs new application patterns. Use specialized examples when the task requires their adapter-specific or backend-specific behavior.
Ordinary visual examples open a native Wayland window by default. Use
`--frames N` for finite runs where supported and check each entry point
for an explicit offscreen mode.

## 1. Compilable Examples by Subsystem

### Device, Memory, Compute, Scheduler & Mathematics

| Bazel Target | Source File | Demonstrated Capabilities |
| --- | --- | --- |
| `//examples/device:discovery` | `examples/device/discovery.c` | Vulkan device enumeration, heaps, queues, capabilities, specialized coop-matrix/subgroup/ray-query properties |
| `//examples/memory:buffer` | `examples/memory/buffer.c` | Device-independent buffer creation, host mapping and staged reads, writes and copies |
| `//examples/compute:rotation` | `examples/compute/rotation.c` | Build-time `glslc` + `spirv-val` FP32/FP64 SPIR-V embedding, single & multi-GPU concurrent async `sulfur_compute_submit`/`wait`, native verification |
| `//examples/scheduler:rotation` | `examples/scheduler/rotation.c` | Automatic multi-device partitioning & profiling via `sulfur_scheduler_execute` |
| `//examples/math:arithmetic` | `examples/math/arithmetic.c` | Scalar and scheduled bulk array arithmetic (`//:sulfur`) |
| `//examples/math:vector` | `examples/math/vector.c` | 2D/3D/4D vector algebra and batch 3D vector ops *(note singular target name!)* |
| `//examples/math:matrix` | `examples/math/matrix.c` | Fixed and dynamic row-major matrices, inversion, determinant, GEMM *(singular target name!)* |
| `//examples/math:quaternion` | `examples/math/quaternion.c` | Quaternion rotations, axis-angle, SLERP/NLERP, batch `rotate_vec3` *(singular target name!)* |
| `//examples/math:transform` | `examples/math/transform.c` | Scalar, native bulk, and scheduled bulk 4×4 affine transforms with diagnostics *(singular target name!)* |
| `//examples/math:reduction` | `examples/math/reduction.c` | Compensated sum, min, max, mean, dot product *(singular target name!)* |
| `//examples/math:pi` | `examples/math/pi.c` | Composite midpoint numerical integration (`sulfur_reduce_integrate_midpoint_f64`) |
| `//examples/math:primitives` | `examples/math/primitives.c` | Pure CPU (`//:sulfur_math_native`) spatial primitive mesh generation & bounds without Vulkan |
| `//examples/math:coordinates` | `examples/math/coordinates.c` | Pure CPU (`//:sulfur_math_native`) Polar, Cylindrical, Spherical, Geodetic, custom charts & reference frames |

### Formats, Scene, Event, Runtime, Input & Embedding (Headless / CLI)

| Bazel Target (and `//examples:*` alias) | Source File | Demonstrated Capabilities |
| --- | --- | --- |
| `//examples/format:png`, `:jpeg` | `examples/format/png.c`, `jpeg.c` | CPU-only PNG & JPEG metadata inspection and RGBA8 decoding (`//:sulfur_format_image`) |
| `//examples/format:svg`, `:svg_elements` (`:svg`, `:svg_elements`) | `examples/format/svg.c`, `svg_elements.c` | CPU-only SVG parsing, DOM traversal, geometric bounds & hit testing (`//:sulfur_format_svg`) |
| `//examples/scene:shared_hierarchy` (`:shared_hierarchy`) | `examples/scene/shared_hierarchy.c` | Headless `//:sulfur_scene` definition DAGs, shared occurrences, sealing, overrides without Vulkan |
| `//examples/event:dispatcher`, `:timers` (`:event_dispatcher`, `:event_timers`) | `examples/event/dispatcher.c`, `timers.c` | Prioritized `sulfur_event_context` pub/sub, consumption, `sulfur_event_loop` `timerfd` timers |
| `//examples/input:discovery` (`:input_discovery`) | `examples/input/discovery.c` | Headless `SULFUR_INPUT_BACKEND_APPLICATION` device/control registration, state & event dispatch |
| `//examples/runtime:headless` (`:runtime_headless`) | `examples/runtime/headless.c` | Headless 13-phase `sulfur_runtime` fixed/variable timestep lifecycle |
| `//examples/embed:languages` | `examples/embed/languages.c`, `examples/embed/sandbox_workloads.c` | CPython and QuickJS embedding, typed buffers and Event callbacks, plus dedicated workers for Python, JavaScript, Java and WebAssembly |

### Windowing, Graphics, Materials, Scenes, Animation & UI (Windowed + `--frames N` / `--headless`)

| Bazel Target (and `//examples:*` alias) | Source File | Demonstrated Capabilities |
| --- | --- | --- |
| `//examples/video:play` | `examples/video/play.c` | Generic video loading, integrated playback, and Graphics video textures |
| `//examples/window:window` | `examples/window/window.c` | Compare Automatic, libdecor, Sulfur Vulkan, and borderless modes with the same native window and Vulkan content |
| `//examples/window:geometry`, `:polygons`, `:textures`, `:text` | `examples/window/{geometry,polygons,textures,text}.c` | Planar geometry, concave hole triangulation, texture atlases & partial updates, TrueType metrics & rotated UTF-8 text |
| `//examples/window:spatial`, `:coordinates`, `:dimensions` | `examples/window/{spatial,coordinates,dimensions}.c` | Perspective/orthographic 3D + planar overlays, per-pane coordinate spaces, 5-pane mixed 2D/isometric/3D/virtual composition |
| `//examples/window:sprite_geometry` | `examples/window/sprite_geometry.c` | Alpha-silhouette `sulfur_graphics_sprite_geometry` error/vertex trade-offs |
| `//examples/window:balls` (`:balls`) | `examples/window/balls.c` | Fixed-timestep `sulfur_circles_step_f32` physics visualized in a Wayland pane |
| `//examples/window:panes`, `:buffered_panes`, `:virtual_pane`, `:hybrid` | `examples/window/{panes,buffered_panes,virtual_pane,hybrid}.c` | Direct, retained, GPU-buffered, offscreen virtual, and adaptive `--retention` hybrid panes |
| `//examples/window:vulkan_interop` (`:vulkan_interop`) | `examples/window/vulkan_interop.c` | Custom `VkPipeline` recorded inline via `sulfur_graphics_draw_native` sharing `sulfur_graphics_geometry` buffers |
| `//examples/graphics:graphics_demo` (`:graphics_demo`) | `examples/graphics/graphics_demo.c` | Comprehensive multi-pane spatial/planar/text/sprite/buffered/virtual showcase |
| `//examples/graphics:images` (`:images`) | `examples/graphics/images*.c` | Consolidated PNG, JPEG (baseline/progressive/grayscale), and SVG gallery with Sulfur UI navigation, sampling/scale controls, CSS stylesheets, sprite silhouettes & external file loading |
| `//examples/graphics:geometry` | `examples/graphics/geometry*.c` | Consolidated Geometry (`primitives`, `mesh-construction`), Surface Normals (`normals`), Materials (`materials-traditional`, `materials-pbr`), Lighting (`lighting-area`, `lighting-environment`, `lighting-scene`), and Shadows (`shadows`) gallery with Sulfur UI category/demo controls and shared resource reuse |
| `//examples/graphics:obj` (`:obj`) | `examples/graphics/obj.c` | Interactive orbit/zoom Wavefront OBJ/MTL viewer |
| `//examples/graphics:fbx` | `examples/graphics/fbx.c` | FBX scene, external clip binding (`--animation`), skeletal skinning, morphs, CPU vs Vulkan deformers, `sulfur_graphics_scene_renderer` |
| `//examples/graphics:x3d` | `examples/graphics/x3d.c`, `examples/graphics/x3d_remote.c` | Native XML X3D gallery with on-selection HTTP loading, Scene rendering, runtime sensors and optional Script. Supports `--scene N`, `--frames N` and `--no-scripts`. |
| `//examples/graphics:procedural_forest`, `:shared_buildings`, `:shared_animation` | `examples/graphics/shared_occurrences.c` | Shared definitions & occurrences, live shared vs per-occurrence edits, independent morph animation phases + shadows |
| `//examples/graphics:mixed_coordinates`, `:planetary_frames`, `:custom_coordinates` | `examples/graphics/coordinate_scene.c` | Shared markers across Cartesian/cylindrical/geodetic frames; FP64 N-body + rotating geodetic frame; nonlinear custom chart + `sulfur_geometry_map_coordinates` |
| `//examples/ui:buttons`, `:checkboxes`, `:sliders`, `:panes`, `:runtime` | `examples/ui/*.c` | Standard & nine-slice SVG-skinned UI controls, direct/buffered/virtual UI panes, zero-idle event-driven `sulfur_runtime` |
| `//examples/ui:layout` | `examples/ui/layout.c` | Resizable nested panes, fixed and weighted sizing, box model, wrapping, scrolling, pane-based modals, and direct and buffered drawing. Supports `--headless` and `--frames N`. |
| `//examples/ui:controls`, `//examples/ui:modals` | `examples/ui/controls.c`, `examples/ui/modals.c` | Interactive control gallery and dedicated pane-based modal example |
| `//examples/ui:dropdowns` | `examples/ui/dropdowns.c` | Pane-based menus, selects, and native typeahead, with nested submenus and constrained SVG popups |
| `//examples/ui:pane_decorations` | `examples/ui/pane_decorations.c` | Nested tabs, row and column splitters, overlay and reserved scrollbars, SVG artwork, retained Vulkan drawing, and resizing. Supports `--headless` and `--frames N`. |
| `//examples/ui:showcase` | `examples/ui/showcase.c` | Combined tabbed gallery with editors, collections, progress, and modal variations. The `modal_variations`, `collections` and `progress` targets start on their matching tab. Supports `--headless` and `--frames N`. |

---

## 2. Canonical Application Recipes

Every recipe lists: **(A) Headers**, **(B) Bazel `deps`**, **(C) Initialization Order**, and **(D) Cleanup Order**.

### Recipe 1: Native Mathematical CLI (Zero Vulkan)
- **Headers**: `<sulfur/math.h>`
- **Deps**: `["//:sulfur_math_native"]`
- **Init / Run**: Call scalar/vector/matrix/quaternion/transform/coordinate/`sulfur_primitive_*` routines directly (no context needed). See `examples/math/primitives.c` and `examples/math/coordinates.c`.
- **Cleanup**: `sulfur_matrix_destroy` / `sulfur_primitive_mesh_destroy` / `sulfur_surface_normals_destroy` / `sulfur_contours_free_f64` for any heap outputs.

### Recipe 2: Headless Adaptive Math & Scientific Computation
- **Headers**: `<sulfur/math.h>`
- **Deps**: `["//:sulfur"]`
- **Init / Run**: `sulfur_math_context_create(&ctx)` -> run bulk math, `sulfur_matrix_solve`, `sulfur_fft_1d_f64`, `sulfur_sort_f64`, `sulfur_nbody_step_f64`, or `sulfur_ode_rk4_f64` -> optional `sulfur_math_last_diagnostics(ctx, &diag)`. See `examples/math/transform.c` and `examples/math/pi.c`.
- **Cleanup**: `sulfur_math_context_destroy(ctx)` -> `free` caller buffers.

### Recipe 3: Direct Vulkan Compute vs Adaptive Multi-Device Scheduler
- **Headers**: `<sulfur/compute.h>` (direct) or `<sulfur/scheduler.h>` (adaptive)
- **Deps**: `["//:sulfur"]` (+ build-time `@vulkan_sdk_tools//:bin/glslc` & `spirv-val` `genrule`s)
- **Direct Init**: `sulfur_compute_program_create` -> `sulfur_compute_prepare(program, &pipeline)` -> `sulfur_buffer_create(&desc, &buffer)` -> `sulfur_buffer_write` -> `sulfur_compute_execute[_batch]` -> `sulfur_buffer_read` (`examples/compute/rotation.c`).
- **Direct Cleanup**: `sulfur_buffer_destroy` -> `sulfur_compute_pipeline_destroy` -> `sulfur_compute_program_destroy`.
- **Adaptive Init / Cleanup**: `sulfur_compute_program_create` -> `sulfur_scheduler_create` -> `sulfur_scheduler_execute` -> `sulfur_scheduler_result_destroy` -> `sulfur_scheduler_destroy` *(before program!)* -> `sulfur_compute_program_destroy` (`examples/scheduler/rotation.c`).

### Recipe 4: Scientific Visualization & Native Desktop Window
- **Headers**: `<sulfur/window.h>`, `<sulfur/graphics.h>`, `<sulfur/input.h>`, `<sulfur/math.h>`
- **Deps**: `["//:sulfur", "//:sulfur_graphics", "//:sulfur_window", "//:sulfur_input"]`
- **Init**: `sulfur_event_context_create` -> `sulfur_event_loop_create` -> `sulfur_input_context_create` -> `sulfur_input_attach_event_loop` -> `sulfur_window_context_create` -> `sulfur_window_attach_event_loop` -> `sulfur_window_attach_input` -> `sulfur_window_create` -> `sulfur_window_context_get_graphics` -> create GPU geometry/textures.
- **Loop**: Step simulation (`sulfur_nbody_step_f64` / `sulfur_circles_step_f32`) -> `sulfur_event_loop_poll` -> `sulfur_event_loop_dispatch` -> `sulfur_window_frame_begin` -> `sulfur_graphics_clear` -> draw spatial/planar data + `sulfur_graphics_draw_font_text` -> `sulfur_window_frame_end` until `sulfur_window_should_close(win)`. See `examples/window/balls.c` and `examples/graphics/coordinate_scene.c`.
- **Cleanup**: Destroy GPU geometry/textures/fonts -> `sulfur_window_detach_input` -> `sulfur_window_detach_event_loop` -> `sulfur_window_destroy_checked` -> `sulfur_window_context_destroy_checked` -> `sulfur_input_context_destroy` -> `sulfur_event_loop_destroy` -> `sulfur_event_context_destroy`.

### Recipe 5: Interactive Desktop UI Application (Event-Driven Runtime)
- **Headers**: `<sulfur/ui.h>`, `<sulfur/runtime.h>`, `<sulfur/window.h>`
- **Deps**: `["//:sulfur_ui", "//:sulfur_runtime", "//:sulfur_window"]`
- **Init**: `sulfur_runtime_create` (`SULFUR_RUNTIME_EVENT_DRIVEN`, `render_on_demand = true`) -> borrow `events` & `loop` -> create & attach `sulfur_input_context` and `sulfur_window_context` + `sulfur_window` -> `sulfur_ui_context_create` (with `invalidate` calling `sulfur_runtime_request_render`) -> create `button`/`checkbox`/`slider` controls -> subscribe to `sulfur_ui_*_event_type` & `sulfur_window_event_type` via `sulfur_runtime_on` -> register `SULFUR_RUNTIME_RENDER` hook calling `sulfur_window_frame_begin` + `sulfur_ui_render` + `sulfur_window_frame_end` + `sulfur_ui_clear_dirty` -> `sulfur_runtime_run`. See `examples/ui/runtime.c`.
- **Cleanup**: `sulfur_ui_context_destroy` -> detach input/loop & destroy window/window_context -> `sulfur_input_context_destroy` -> `sulfur_runtime_destroy`.

### Recipe 6 — Display generated geometry

Generate a primitive using `<sulfur/math/geometry.h>` and `//:sulfur_math_native`. Upload it with `sulfur_graphics_mesh_create_from_primitive` from `<sulfur/graphics_mesh.h>` and `//:sulfur_graphics_mesh`. Destroy the CPU primitive after uploading, then draw in an active frame with `sulfur_graphics_draw_mesh`. End the frame before releasing the mesh and target. For a material or topology editing workflow, use the neutral [Mesh](mesh-construction.md) representations.

### Recipe 7 — Load, animate and display a scene

Use [Scene documents](scene.md) to load a location, create an instance, and run its behavior. Use `//:sulfur_graphics_scene` and `<sulfur/graphics_scene.h>` to prepare the evaluated instance and draw it in the active frame. Enable the X3D adapter in the build or SDK for X3D resources. Use [native Scene](scene.md) or [Animation](animation.md) when building scene definitions or controlling custom evaluation. The SDK consumer and generic scene tests referenced there demonstrate ordinary loading. The graphics FBX and X3D galleries illustrate specialized viewer features.

### Recipe 8: Textured Materials, Environmental IBL, Area Lights, and Shadows
- **Headers**: `<sulfur/graphics.h>`, `<sulfur/format/image.h>` (and `<sulfur/graphics_mesh.h>` / `<sulfur/graphics_scene.h>` for meshes/scenes)
- **Deps**: `["//:sulfur_graphics", "//:sulfur_format_image"]` (+ `//:sulfur_window` if windowed)
- **Init**: Open target -> `sulfur_image_load` -> `sulfur_graphics_texture_create_from_image` (free `sulfur_image`) -> `sulfur_graphics_environment_create(gfx, &env_src, &quality, &env)` -> `sulfur_graphics_shadow_atlas_create(gfx, 2048, 2048, 0, &atlas)` -> `sulfur_graphics_lit_material_init(&mat, SULFUR_GRAPHICS_SHADING_PBR)`.
- **Per-Frame**: Configure punctual + `SULFUR_GRAPHICS_LIGHT_AREA` lights -> `sulfur_graphics_shadow_views` + `sulfur_graphics_shadow_pack` + `sulfur_graphics_shadow_render` *(outside main frame!)* -> `sulfur_graphics_begin` -> `sulfur_graphics_draw_environment` -> `sulfur_graphics_draw_spatial_lit` (with `shadow_atlas` and `environment_map` in `sulfur_graphics_lighting`) -> `sulfur_graphics_end`. See `examples/graphics/geometry_materials.c`, `examples/graphics/geometry_lighting.c`, and `examples/graphics/geometry_shadows.c`.
- **Cleanup**: End frames -> `sulfur_graphics_target_destroy(atlas)` -> `sulfur_graphics_environment_destroy(env)` -> `sulfur_graphics_texture_destroy` -> `sulfur_graphics_geometry_destroy` -> target/context destroy.

### Recipe 9: Headless Offscreen Rendering & Pixel Readback
- **Headers**: `<sulfur/graphics.h>` (plus optional `<sulfur/graphics_svg.h>` or `<sulfur/graphics_scene.h>`)
- **Deps**: `["//:sulfur_graphics"]` *(no `//:sulfur_window` or Wayland needed!)*
- **Init / Run**: `sulfur_graphics_context_create(&gfx)` -> `sulfur_graphics_offscreen_target_create(gfx, w, h, &target)` (or `_create_hdr`) -> create GPU resources -> `sulfur_graphics_begin(target, w, h, 1)` -> `sulfur_graphics_clear` -> draw -> `sulfur_graphics_end(target)` -> `sulfur_graphics_target_read_rgba8(target, pixels, w * h * 4)` (or `_read_rgba32f`). See `examples/window/virtual_pane.c` (`--headless`) and `tests/integration/format/lighting_test.c`.
- **Cleanup**: Destroy GPU resources -> `sulfur_graphics_target_destroy(target)` -> `sulfur_graphics_context_destroy(gfx)`.

### Recipe 10 — Run a script with native bindings

Include `<sulfur/embed.h>` and `<sulfur/embed/binding.h>`. Supply the needed adapter through the build or SDK. Open an initialized context with `sulfur_embed_context_open`, register the bindings, and call `sulfur_embed_execute`. For a self-contained trusted script use `sulfur_embed_load` or `sulfur_embed_load_memory`. Release any returned runtime values before destroying the context on its owner thread. See [Embedding](embedding.md) and `//examples/embed:languages`.
