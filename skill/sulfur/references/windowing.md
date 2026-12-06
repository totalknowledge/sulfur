# Windowing Subsystem

**Header**: `<sulfur/window.h>`
**Build** — Use `//:sulfur_pane` or SDK `sulfur-pane` for virtual panes and pane layout. Use `//:sulfur_window` or `sulfur-window` for native Wayland windows. Both expose the pane declarations in `<sulfur/window.h>`.

Sulfur Windowing manages native Linux Wayland connections, `xdg-shell` toplevels, decorations, multi-window lifecycles, panes, and swapchain presentation—while Graphics owns all Vulkan rendering and GPU resources. Never create a competing Wayland `wl_display` or swapchain wrapper when `//:sulfur_window` meets the requirement.

## 1. Window Contexts, Multi-Window Creation, and Configuration

```c
sulfur_window_context *win_ctx = NULL;
sulfur_window_context_create(&win_ctx);

sulfur_graphics_context *gfx = NULL;
sulfur_window_context_get_graphics(win_ctx, &gfx); /* Borrowed! Do not destroy gfx! */

sulfur_window_config cfg;
sulfur_window_config_default(&cfg); /* "Sulfur", 1280x720, resizable, visible, decorated */
cfg.title = "Simulation Viewer";

sulfur_window *win = NULL;
sulfur_window_create(win_ctx, &cfg, &win); /* Or pass NULL for defaults */
```
- **Multiple Windows**: One `sulfur_window_context` owns one Wayland connection and one shared `sulfur_graphics_context`, and can create/present **multiple independent `sulfur_window`s**. Closing one window sets `sulfur_window_should_close(win)` for that window alone without closing sibling windows.
- **Configuration Validation**: Non-null `sulfur_window_config` must specify nonzero `width` and `height` (`<= INT32_MAX`), `min <= width <= max` when `max != 0`, and `strlen(title) < 128` (`SULFUR_STATUS_INVALID_RANGE` otherwise).
- **Decorations**: Set `cfg.decoration_mode` to `SULFUR_WINDOW_DECORATION_AUTO`, `LIBDECOR`, `SULFUR`, or `NONE` with the same prefix. Automatic and explicit libdecor requests both prefer native decorations and use a Vulkan Sulfur frame if native chrome cannot be established. An explicit mode overrides `decorated`. Automatic with `decorated = false` keeps the borderless request.
- Inspect `info.decoration_mode` and `info.decoration_provider` to distinguish the selected path from the effective frame. Prefer compositor decoration negotiation where available. On client-only compositors, use libdecor's standard runtime selection and wait for the configured frame state before Vulkan presentation. Sulfur finishes fallback selection before presenting application content. The build uses official libdecor headers from pkg-config. The runtime library loads optionally.
- Use `sulfur_window_set_application_icon(window, image)` to copy sRGB RGBA8 pixels to the Wayland toplevel icon protocol. A `NULL` image restores the compositor default. The update applies on the next surface commit. Handle `SULFUR_STATUS_UNSUPPORTED` when the compositor or decoration provider lacks support. Use `sulfur_window_set_title_icon` for Sulfur-drawn decorations.

## 2. Logical vs Framebuffer Coordinates and Resize Handling

Query requested vs compositor-confirmed state via `sulfur_window_get_requested_info` and `sulfur_window_get_info(win, &info)`:
- `info.logical_width` / `info.logical_height` (`== info.width` / `info.height`): Logical content dimensions used for pane bounds, orthographic UI projections, and pointer/touch coordinates.
- `info.display_scale` & `info.framebuffer_width` / `info.framebuffer_height`: Physical swapchain pixel dimensions (`logical * display_scale`).
- `info.outer_width` / `info.outer_height`: Includes Sulfur CSD title bar when client-decorated, equals content size when borderless, and is **`0` when frame geometry is unavailable**, including server and libdecor decorations.
- **Resize Handling**: When the compositor sends an `xdg_toplevel.configure` (`SULFUR_WINDOW_CONFIGURED` on `sulfur_window_event_type`), Sulfur updates `info.logical_width/height`, invalidates the window's default pane, and recreates the swapchain safely while retiring in-flight swapchain images via presentation fences (or image reacquisition tracking). Set `SULFUR_WSI_TRACE=1` in the environment to trace swapchain generations and presentation fences on `stderr`.

## 3. Native, Buffered, and Virtual Panes

- **Default Pane**: Every `sulfur_window` owns a default pane (`sulfur_window_get_default_pane(win, &pane)`) at stacking order `0` that tracks the window's logical content size automatically. **Never call `sulfur_pane_destroy` on the default pane!**
- **Additional Window Panes**: `sulfur_pane_create(win, &pane_cfg, &pane)` creates independent clipped logical rectangles (`bounds = {x, y, width, height}` relative to top-left content corner; may overlap or extend outside the window). Default `config == NULL` covers the window above existing panes.
  - Mutate dynamically with `sulfur_pane_set_bounds`, `sulfur_pane_set_size`, `sulfur_pane_set_stacking_order`, `sulfur_pane_set_visible`, `sulfur_pane_set_retention_override`, `sulfur_pane_invalidate`, and `sulfur_pane_destroy`.
- **Buffered Panes (`pane_cfg.buffered = true`)**: Retain their rendered content in a dedicated GPU image across frames (`sulfur_pane_frame_reuse(pane)` composites without redrawing).
- **Virtual Panes (`sulfur_pane_create_virtual(gfx, w, h, &vpane)`)**: Windowless offscreen panes (`sulfur_pane_get_window(vpane) == NULL`). Obtain their texture with `sulfur_pane_get_texture(vpane, &borrowed_tex)` for compositing. Calling window-only setters (`set_bounds`, `set_stacking_order`, `set_visible`) on a virtual pane returns `SULFUR_STATUS_UNSUPPORTED`; resize with `sulfur_pane_set_size`.

### Virtual panes without native windows

Create a standalone Graphics context, call `sulfur_pane_create_virtual(graphics, width, height, &pane)`, then record with `sulfur_pane_frame_begin(pane, &target)` and `sulfur_pane_frame_end(pane)`. Draw into the borrowed target. Use `sulfur_pane_get_texture` to obtain its borrowed texture for compositing or use the target for supported readback. Destroy the pane before Graphics. The [external SDK consumer](../../../../tests/integration/distribution/consumer.c) checks this path with the scoped Pane package.

### Pane layout

Set `sulfur_pane_set_layout` to arrange ordinary, row, or column panes. Native window roots use the window dimensions, virtual roots use `sulfur_pane_set_size`, and detached roots use `sulfur_pane_arrange`. Membership borrows child panes. Removing a child or destroying its parent detaches it, and its original owner remains responsible for destruction. Child panes must use the same window association as their parent.

Width and height include padding and borders. Margins and gaps are additional. Primary-axis percentages use the remaining dimension after margins and gaps. Intrinsic measurement uses preferred sizes for indefinite Percent and Fill dimensions. Fill weights divide the remaining space subject to constraints. Shrinking is opt-in. A scroll viewport uses its explicitly configured preferred size for intrinsic measurement and exposes its content extent and offsets with `sulfur_pane_get_scroll`.

Use `sulfur_pane_get_layout_bounds` for the resolved outer and content rectangles. Native pane frames clip to applicable ancestors. Layout does not change the direct, buffered, virtual, or retained rendering strategy. Draw detached pane appearance into an active target with `sulfur_pane_draw_background`. In applications with custom Graphics input, use `sulfur_pane_scroll_at` to apply unhandled scroll deltas to a pane hierarchy.

Use `sulfur_pane_id` for stable process-local pane identifiers. UI pane
decorations reserve space before computing the application content bounds, or
overlay that content as configured. A native or virtual pane's frame records
its decorations with the pane, so retained pane replay includes the chrome.
Use the existing UI context for detached panes and modal decorations.

## 4. Frame Lifecycle, Event Collection, Close Handling, and Cleanup

### Two Event Collection Modes
1. **Standalone Window Polling** (no `sulfur_event_loop` needed):
   - Call `sulfur_window_poll_events(win_ctx)` (non-blocking) or `sulfur_window_wait_events(win_ctx)` (blocking) each iteration.
2. **Integrated `sulfur_event_loop` (+ optional `sulfur_input_context`)**:
   - `sulfur_window_attach_event_loop(win_ctx, loop)` (publishes `sulfur_window_event_type`: `SULFUR_WINDOW_CONFIGURED`, `SULFUR_WINDOW_CLOSE_REQUESTED`).
   - `sulfur_window_attach_input(win_ctx, input)` (initializes Wayland seat keyboard/pointer/touch on `input`, tagged with `info.id`).
   - Detach in reverse order before teardown (`sulfur_window_detach_input` -> `sulfur_window_detach_event_loop`).

### Frame Recording & Close Semantics
- Either draw directly into the window (`sulfur_window_frame_begin(win, &target)` -> draw -> `sulfur_window_frame_end(win)`) **or** record/reuse individual panes (`sulfur_pane_frame_begin/end` or `sulfur_pane_frame_reuse`) followed by `sulfur_window_frame_begin` + `sulfur_window_frame_end` to composite and commit! Never call `sulfur_graphics_target_destroy` on the borrowed `target`.
- **Close Handling**: User close button or `sulfur_window_request_close(win)` sets `sulfur_window_should_close(win) == true`, stops new swapchain submissions, cancels active frames/capture, and emits one `SULFUR_WINDOW_CLOSE_REQUESTED` event. It does **not** free `win`.
- **Checked Cleanup**: Prefer `sulfur_window_destroy_checked(win)` and `sulfur_window_context_destroy_checked(win_ctx)`. If a borrowed Graphics resource keeps cleanup busy (`SULFUR_STATUS_RESOURCE_BUSY`), ownership is preserved so you can destroy dependent GPU objects (`meshes`, `geometries`, `textures`, `fonts`, `virtual panes`) **before** retrying `sulfur_window_context_destroy_checked`!

## 5. Documented Wayland Capabilities and Limitations

- **No absolute desktop positioning**: Wayland prohibits clients from setting global `(x, y)` screen coordinates.
- **Compositor authority**: `sulfur_window_set_fullscreen`, `sulfur_window_set_maximized`, and `sulfur_window_request_minimize` are advisory requests; inspect `sulfur_window_get_info` (`fullscreen`, `maximized`, `minimized` via `xdg-shell` suspended state) for actual state.
- **Explicitly Unsupported Operations**:
  - `sulfur_window_set_visible(win, false)` -> returns `SULFUR_STATUS_UNSUPPORTED` (hiding mapped Wayland windows is unsupported; `visible = true` presents an initial solid frame if unmapped).
  - `sulfur_window_request_restore(win)` -> unconditionally returns `SULFUR_STATUS_UNSUPPORTED`.

See `examples/window/window.c`, `examples/window/panes.c`, `examples/window/buffered_panes.c`, `examples/window/virtual_pane.c`, and `examples/window/hybrid.c`.

For event-driven redraws, use `sulfur_window_frame_present` to distinguish a
frame accepted for presentation from a transient swapchain skip. Keep the
redraw pending when the function succeeds with `presented = false`, and
process window events before the next attempt.
