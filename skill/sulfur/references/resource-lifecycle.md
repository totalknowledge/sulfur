# Resource Lifecycle and Ownership Reference

Every Sulfur resource has an explicit owner, thread contract, and teardown order. Never rely on process exit to clean up Vulkan, Wayland, or interpreter handles.

## 1. Ownership Categories Across Sulfur

| Category | Meaning | Representative Examples |
| --- | --- | --- |
| **Owned Handles** | Created via `*_create` / `*_init` / `*_open` / `*_load_*` / `*_build`; caller **must** invoke the matching `*_destroy` / `*_close` | `sulfur_device`, `sulfur_buffer`, `sulfur_compute_program`, `sulfur_compute_pipeline`, `sulfur_scheduler`, `sulfur_math_context`, `sulfur_primitive_mesh`, `sulfur_mesh`, `sulfur_image`, `sulfur_obj`, `sulfur_fbx`, `sulfur_model`, `sulfur_svg`, `sulfur_scene_instance`, `sulfur_graphics_context` (standalone), `sulfur_graphics_geometry`, `sulfur_graphics_texture`, `sulfur_graphics_mesh`, `sulfur_graphics_scene_renderer`, `sulfur_window_context`, `sulfur_window`, `sulfur_ui_context`, `sulfur_embed_context` |
| **Borrowed Pointers** | Valid only while their parent owner lives (or until the next mutating edit); **never** pass to `free()` or `*_destroy`! | `sulfur_window_context_get_graphics`, `sulfur_window_frame_begin` (`target`), `sulfur_window_get_default_pane`, `sulfur_graphics_get_device`, `sulfur_graphics_get_native`, `sulfur_graphics_get_default_font`, `sulfur_graphics_target_get_texture`, `sulfur_pane_get_texture`, `sulfur_graphics_sprite_geometry_get_geometry`, `sulfur_mesh_view`, `sulfur_obj_get_mesh`, `sulfur_fbx_get_scene`, `sulfur_model_get_scene`, `sulfur_x3d_get_scene`, `sulfur_runtime_get_events`, `sulfur_runtime_get_event_loop`, `sulfur_embed_native` |
| **Ownership Transfer** | Ownership moves explicitly from callee to caller (or vice versa) | `sulfur_graphics_target_take_texture` (target -> caller); `sulfur_polygon_triangulate_f32` `indices` & `sulfur_mesh_{generate_normals,remove_unreferenced,deduplicate}` remap arrays (`free()` by caller); `sulfur_ui_*_set_skin_{memory,file}` (internal SVG owned by control, unlike `_svg` which borrows!) |
| **Reference-Counted Internals** | Underlying object survives until all holders release it, though each public handle becomes invalid as soon as its own destroy runs | `sulfur_device_context`'s `VkInstance` (kept alive by open `sulfur_device`s); sealed native `sulfur_scene` (kept alive by `sulfur_scene_instance`s); `sulfur_embed_value` (`retain`/`release`); queued `sulfur_window_event` window struct |
| **Application-Owned Descriptors** | Structs/arrays/callbacks whose memory is owned by the caller and borrowed across calls | `sulfur_mesh_asset` arrays & `const sulfur_image *` entries; `sulfur_coordinate_system`, `sulfur_coordinate_custom`, `sulfur_reference_frame`; `sulfur_embed_binding` & `sulfur_embed_native_class` descriptors |

## 2. Thread Affinity Rules

| Subsystem / Handle | Thread Safety & Affinity Contract |
| --- | --- |
| `sulfur_math_*` native functions & read-only `sulfur_scene_asset` | Stateless / thread-safe when operating on disjoint caller buffers |
| `sulfur_device`, `sulfur_buffer`, `sulfur_compute_pipeline`, `sulfur_graphics_context` | **Externally synchronized per device/context.** Separate `sulfur_device`s may submit concurrently; shared `VkQueue` interop must serialize host queue access |
| `sulfur_scheduler`, `sulfur_math_context`, `sulfur_scene_instance` | **Single host caller at a time** per instance (internal worker pools are managed privately) |
| `sulfur_event_context` | `sulfur_event_enqueue` is **thread-safe**; `emit`/`dispatch`/`on`/`off` serialize internally |
| `sulfur_event_loop` | Bound to creating **owner thread** (`poll`, `wait`, `add_source`, timers, `destroy`); **only `sulfur_event_loop_wake` and `sulfur_event_loop_stop`** are cross-thread safe |
| `sulfur_input_context` | **Strict owner thread** for **all** calls including `destroy` (`!owner_thread` silently no-ops `destroy` or returns `INVALID_ARGUMENT`) |
| `sulfur_embed_context` | The current owner initializes, executes, releases values and destroys the context. The owner can explicitly release an idle context that supports handoff. Another thread can acquire it. Interruptible contexts accept cross-thread interruption. |

## 3. Active Frames, Pending GPU Work, Deferred Destruction, and `RESOURCE_BUSY`

Understanding why Sulfur returns `SULFUR_STATUS_RESOURCE_BUSY` prevents leaks and crashes:

1. **Pending Compute (`sulfur_compute_submit[_batch]`)**:
   - While an async `sulfur_compute_execution` is unwaited on `device`, calling `sulfur_buffer_{read,write,copy,map}` on `device` returns `RESOURCE_BUSY`.
   - Calling `sulfur_buffer_destroy(buf)` during a pending compute dispatch **defers** Vulkan `vkDestroyBuffer` until completion (`destroy_pending = true`), invalidating `buf` immediately for the caller.
   - `sulfur_compute_pipeline_destroy`, `sulfur_compute_program_destroy`, and `sulfur_device_close` do **not** defer—they return `RESOURCE_BUSY` while child executions, pipelines, or buffers exist!
2. **Active Graphics Frames (`sulfur_graphics_begin` / `sulfur_window_frame_begin` / `sulfur_pane_frame_begin`)**:
   - Every geometry, texture, font, mesh, deformer, environment, shadow atlas, and native callback resource recorded into an active frame is referenced until `sulfur_graphics_end` / `sulfur_window_frame_end` completes (and GPU submission finishes on target teardown or `sulfur_graphics_target_wait`).
   - Destroying `sulfur_graphics_{geometry,texture,font,mesh,mesh_deformer,environment,scene_renderer}` or `sulfur_graphics_context` during an active frame returns `RESOURCE_BUSY`.
   - To relinquish an application-owned geometry or texture while frame references remain, use `sulfur_graphics_geometry_release` or `sulfur_graphics_texture_release` and stop using the handle. Use checked destruction when the caller needs to retain ownership on `RESOURCE_BUSY`.
3. **Retained Direct Panes (`sulfur_pane`)**:
   - A direct pane retains command references to every `sulfur_graphics_geometry`, `sulfur_graphics_mesh`, `sulfur_graphics_font`, and `sulfur_graphics_draw_native` user state recorded in its last frame so `sulfur_pane_frame_reuse` can replay them!
   - Call `sulfur_pane_invalidate(pane)` before checked destruction of resources referenced by its retained frame. Releasing a busy texture invalidates frames that sample it.

## 4. Canonical Creation and Destruction Sequences

Always destroy in **strict reverse dependency order**:

### A. Device, Memory, Compute & Scheduler
- **Create**: `sulfur_compute_program_create` -> `sulfur_compute_prepare(program, &pipeline)` -> `sulfur_buffer_create(&desc, &buffer)` -> `sulfur_compute_submit`. For partitionable host workloads use `sulfur_scheduler_create` and `sulfur_scheduler_execute`.
- **Destroy**: `sulfur_compute_wait` & `sulfur_compute_execution_destroy` -> `sulfur_buffer_destroy` -> `sulfur_scheduler_result_destroy` & `sulfur_scheduler_destroy` -> `sulfur_compute_pipeline_destroy` -> `sulfur_compute_program_destroy` -> `sulfur_device_close` -> `sulfur_device_destroy` (if not already destroyed).

### B. Imported Scene document and Graphics

Load with `sulfur_scene_load`, create an instance and optionally a runtime, then prepare and draw using a Graphics Scene renderer. Destroy the renderer and runtime before the instance, then destroy the document. Consult [Scene](scene.md) for the full lifecycle and use the native asset ownership rules below when composing custom scenes.
- **Create**: For an application-authored asset, use `sulfur_scene_create` and `sulfur_scene_get_asset` -> `sulfur_scene_instance_create` -> open window or offscreen target -> `sulfur_graphics_scene_renderer_create` (or manual `sulfur_graphics_mesh_create` -> `create_occurrence_variant` -> `deformer_create`).
- **Destroy**:
  1. End any active frames (`sulfur_window_frame_end` / `sulfur_graphics_end`) and call `sulfur_pane_invalidate` on retained panes (or `sulfur_graphics_target_wait` for custom native Vulkan resources).
  2. Destroy `sulfur_graphics_scene_renderer_destroy` (or manual: `sulfur_graphics_mesh_deformer_destroy` -> variant `sulfur_graphics_mesh_destroy` -> base `sulfur_graphics_mesh_destroy` -> `sulfur_graphics_environment_destroy` -> shadow atlas `sulfur_graphics_target_destroy`).
     Clearing or replacing an occurrence shader binding releases the renderer's program reference. Destroying the renderer releases all its bindings. Keep borrowed textures alive for the binding and any recorded draws.
  3. Destroy standalone offscreen targets (`sulfur_graphics_target_destroy`) and standalone `sulfur_graphics_context_destroy` (or for windowed apps, destroy windows/window context).
  4. Destroy `sulfur_scene_instance_destroy`.
  5. Destroy CPU importer (`sulfur_fbx_destroy` / `sulfur_model_destroy` / `sulfur_x3d_destroy`) and any borrowed `sulfur_image` / `sulfur_primitive_mesh` / coordinate frames **last**!

### C. Windowing + Input + UI + Event Loop / Runtime + Embedding
- **Create**:
  1. `sulfur_runtime_create` (borrowing `events` and `loop`) *or* `sulfur_event_context_create` + `sulfur_event_loop_create`.
  2. `sulfur_input_context_create` -> `sulfur_input_attach_event_loop(input, loop)`.
  3. `sulfur_window_context_create` -> `sulfur_window_attach_event_loop(win_ctx, loop)` -> `sulfur_window_attach_input(win_ctx, input)` -> `sulfur_window_create` (borrowing `gfx` via `sulfur_window_context_get_graphics`).
  4. `sulfur_ui_context_create` -> create controls and optionally assign generic visuals. See [UI artwork](ui.md#use-generic-control-artwork) for borrowed and owned setters.
  5. Optional `sulfur_embed_context_open` -> `sulfur_embed_{event_on,timer_add,hook_add,jobs_add}`.
- **Destroy**:
  1. Release all retained `sulfur_embed_value`s on the owner thread -> remove/destroy `sulfur_embed_context_destroy`.
  2. Destroy `sulfur_ui_context_destroy` (destroys registered controls and releases GPU skin textures; release borrowed artwork after its controls or context are destroyed).
  3. Destroy custom `sulfur_pane_destroy` (non-default panes, virtual panes) and application GPU resources (`geometry`, `textures`, `fonts`, `meshes`, `scene_renderer`) created on borrowed `gfx`!
  4. `sulfur_window_detach_input(win_ctx)` -> `sulfur_window_detach_event_loop(win_ctx)` -> `sulfur_window_destroy_checked(win)` -> `sulfur_window_context_destroy_checked(win_ctx)`.
  5. `sulfur_input_detach_event_loop(input)` -> `sulfur_input_context_destroy(input)` (on owner thread!).
  6. `sulfur_runtime_destroy(runtime)` *or* `sulfur_event_loop_destroy(loop)` -> `sulfur_event_context_destroy(events)`.

## 5. Common Failure Cases and Fixes

- **`sulfur_window_context_destroy_checked` returns `SULFUR_STATUS_RESOURCE_BUSY`**: An application-created `sulfur_graphics_geometry`, `sulfur_graphics_texture`, `sulfur_graphics_mesh`, `sulfur_graphics_font`, `sulfur_graphics_environment`, or virtual `sulfur_pane` on the window context's borrowed `sulfur_graphics_context` is still alive. Destroy those GPU objects first, then call `sulfur_window_context_destroy_checked` again.
- **`sulfur_graphics_mesh_destroy` or `sulfur_graphics_geometry_destroy` returns `RESOURCE_BUSY`**: Either a frame is still open (`sulfur_window_frame_end` not called) or a direct `sulfur_pane` retains a replay reference to it. Call `sulfur_pane_invalidate(pane)` first.
- **`sulfur_embed_context_destroy` returns `RESOURCE_BUSY`**: A `sulfur_embed_value` returned by `sulfur_embed_execute` (or retained by the caller) was not passed to `sulfur_embed_value_release` on the owner thread. Release the value and call `sulfur_embed_context_destroy` again.
- **`sulfur_input_context_destroy` leaks or silently does nothing**: Called from a thread other than the thread that called `sulfur_input_context_create`, or `sulfur_event_loop` was destroyed before detaching Input.
