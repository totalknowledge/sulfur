# Graphics Subsystem

**Headers**: `<sulfur/graphics.h>`, `<sulfur/graphics_mesh.h>`, `<sulfur/graphics_scene.h>`, `<sulfur/graphics_svg.h>`
**Bazel Targets**: `//:sulfur_graphics`, `//:sulfur_graphics_mesh`, `//:sulfur_graphics_scene`, `//:sulfur_graphics_svg`, `//:sulfur_graphics_obj`

Vulkan is Sulfur's **sole** rendering backend. Graphics owns one `VkInstance` and logical `sulfur_device` per `sulfur_graphics_context`, selected lazily when the **first target** (window surface, offscreen target, HDR target, or shadow atlas) is created!

> **Critical Initialization Rule**: Always create at least one target (`sulfur_window_create`, `sulfur_graphics_offscreen_target_create[_hdr]`, or `sulfur_pane_create_virtual`) **before** calling `sulfur_graphics_geometry_create`, `sulfur_graphics_texture_create*`, `sulfur_graphics_mesh_create`, `sulfur_graphics_environment_create`, `sulfur_graphics_get_native`, or `sulfur_graphics_get_device`! Before a target selects the physical device, device-backed resource creation has no logical device.

## Draw a visual, display a scene or upload Math geometry

Load artwork with `sulfur_visual_load` or `sulfur_visual_load_memory` from `<sulfur/format.h>`. Use `//:sulfur_format_visual` or SDK `sulfur-format-svg` for loading without Vulkan. Add `//:sulfur_graphics_visual` or SDK `sulfur-graphics-svg` for drawing. Within an active frame, call `sulfur_graphics_draw_visual` from `<sulfur/graphics.h>`. Raster images use textures and SVG retains vector rendering. Keep a loaded visual for repeated draws and release it with `sulfur_visual_destroy`.

```c
#include <sulfur/format.h>
#include <sulfur/graphics.h>

sulfur_status draw_artwork(sulfur_graphics_target *active_target, const char *location,
    float width, float height)
{
    sulfur_visual *visual = NULL;
    sulfur_status status = sulfur_visual_load(location, &visual);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_visual(active_target, visual, 0, 0, width, height);
        sulfur_visual_destroy(visual);
    }
    return status;
}
```

Load before opening a frame when retrieval may be slow. See the [SVG Graphics integration test](../../../../tests/integration/format/svg_graphics_test.c) for both raster and vector draw calls. Use specialized SVG APIs for document inspection or element-specific rendering. Use the neutral image and texture APIs for applications creating or editing pixels directly.

Use `sulfur_graphics_push_state(target)` to save the active mapping and clips. Match it with `sulfur_graphics_pop_state(target)` to restore state and keep the recorded draws or `sulfur_graphics_discard_state(target)` to roll back draws and their retained resources. Close scopes before ending the frame or pane, or clearing the target.

For imported scenes follow the [Scene document workflow](scene.md) and render the evaluated instance with the format-independent renderer below. For Math primitives, use `sulfur_graphics_mesh_create_from_primitive` from `<sulfur/graphics_mesh.h>` with `//:sulfur_graphics_mesh` or SDK `sulfur-graphics`. The upload consumes neutral attributes and indices. Destroy the CPU primitive after upload and draw with `sulfur_graphics_draw_mesh`. Use the neutral Mesh API if supplying custom material associations before upload. See [Primitives](primitive-geometry.md) for the alternatives. For video textures or frame capture, use the [optional Graphics-Video bridge](formats.md#play-video).

## 1. Contexts, Targets, and Frame Recording Order

### Standalone vs Windowed Contexts
- **Standalone / Headless**: `sulfur_graphics_context_create(&gfx)` -> `sulfur_graphics_offscreen_target_create(gfx, w, h, &target)` (sRGB `RGBA8`, premultiplied linear-light blending) or `sulfur_graphics_offscreen_target_create_hdr(gfx, w, h, &target)` (linear `RGBA32F`).
- **Windowed (`<sulfur/window.h>`)**: `sulfur_window_context` creates and owns its `sulfur_graphics_context`; borrow it via `sulfur_window_context_get_graphics(win_ctx, &gfx)` (never destroy a borrowed `gfx`!).
- **Custom `VkSurfaceKHR`**: `sulfur_graphics_target_create(gfx, borrowed_vk_surface, &target)` (caller owns `VkSurfaceKHR` and must call `sulfur_graphics_target_destroy(target)` before destroying the surface).

### Frame Lifecycle & Strict Recording Order
Only **one frame** may be active on a given `sulfur_graphics_target` at a time:

1. **Pre-Frame Passes** (*must* execute **before** beginning the receiver frame):
   - Offscreen / virtual pane updates (`sulfur_pane_frame_begin` ... `sulfur_pane_frame_end`) whose textures will be sampled in the main frame.
   - Shadow atlas updates (`sulfur_graphics_shadow_render`).
   - Deformer updates (`sulfur_graphics_mesh_deformer_update` / `sulfur_graphics_scene_renderer_prepare`).
   - Environment preprocessing (`sulfur_graphics_environment_create` / `_replace`).
   - Animated image uploads (`sulfur_graphics_texture_update_image_frame`) reuse an existing texture created from the first canvas.
2. **Begin Frame**:
   - Raw target: `sulfur_graphics_begin(target, logical_w, logical_h, integer_scale)`
   - Window default frame: `sulfur_window_frame_begin(window, &target)`
   - Individual pane frame: `sulfur_pane_frame_begin(pane, &target)`
3. **Record Ordered Commands** (all draws share one primary command buffer & submission in call order):
   - Optional clear: `sulfur_graphics_clear(target, rgba)` (depth is cleared to `1.0f` automatically at frame/pane start).
   - Optional skybox: `sulfur_graphics_draw_environment(...)`.
   - Spatial 3D geometry, meshes, or `sulfur_graphics_scene_renderer_draw(...)` (`sulfur_graphics_depth_state { test, write, cull, clockwise_front }`; note `write = true` requires `test = true`!).
   - Planar 2D overlays, shapes, gradients, SVG, text, or `sulfur_ui_render(...)` (planar draws neither test nor write depth, so recording them after 3D draws layers crisp overlays on top!).
4. **End / Present Frame**:
   - Raw/offscreen target: `sulfur_graphics_end(target)` (or `sulfur_graphics_present(target)`).
   - Window frame: `sulfur_window_frame_end(window)` (composites visible panes and presents swapchain).
   - Pane frame: `sulfur_pane_frame_end(pane)` (followed by `sulfur_window_frame_begin` / `sulfur_window_frame_end` when presenting a window).
5. **Readback / Synchronization**:
   - `sulfur_graphics_target_wait(target)` — waits on the target's most recent submission fence (rejected if frame is still active).
   - `sulfur_graphics_target_read_rgba8(target, pixels, bytes)` (returns straight-alpha sRGB `RGBA8`) or `sulfur_graphics_target_read_rgba32f(target, floats, float_count)` (linear premultiplied `RGBA32F` on HDR targets).
   - Borrow offscreen GPU texture without CPU readback: `sulfur_graphics_target_get_texture(target, &borrowed_tex)` (or transfer ownership to caller with `sulfur_graphics_target_take_texture(target, &owned_tex)`), or copy into an existing texture with `sulfur_graphics_texture_copy_from_target`.

## 2. Direct, Retained, Buffered, and Hybrid Pane Rendering

Sulfur supports four rendering retention strategies across `<sulfur/graphics.h>` and `<sulfur/window.h>`:

- **Direct Immediate**: Record commands every frame into a non-buffered pane (`buffered = false`).
- **Direct Retained Command Replay**: Call `sulfur_pane_frame_reuse(pane)` on a direct pane in a subsequent window frame—Sulfur replays the recorded command snapshot against the new swapchain image (counts as both a `cache_hit` and a `pane_redraw`). **All geometry, textures, fonts, meshes, and native callback data referenced by that pane must remain alive until `sulfur_pane_invalidate(pane)` or `sulfur_pane_destroy(pane)`!**
- **Buffered Pane (`sulfur_pane_config.buffered = true`)**: Renders into a dedicated GPU image on `sulfur_pane_frame_begin`/`end`; subsequent `sulfur_pane_frame_reuse(pane)` composites the cached GPU texture without re-rasterizing geometry! Moving or restacking a buffered pane preserves its cache; resizing, scale changes, updating a sampled texture, or `sulfur_pane_invalidate` marks it dirty (`sulfur_pane_frame_reuse` returns `SULFUR_STATUS_RESOURCE_BUSY` until redrawn).
- **Virtual Pane (`sulfur_pane_create_virtual(gfx, w, h, &pane)`)**: Windowless offscreen pane (`sulfur_pane_get_window` is `NULL`). Sample its borrowed texture via `sulfur_pane_get_texture(pane, &tex)`. Feedback loops (sampling into itself or while active) are rejected with `INVALID_ARGUMENT` / `RESOURCE_BUSY`.
- **Hybrid Automatic Retention**: `sulfur_graphics_set_retention_preference(gfx, 0.0f..1.0f)` (and per-pane `sulfur_pane_set_retention_override` / `clear_retention_override`) dynamically promotes high-cost, frequently reused visible panes to buffered GPU images within a memory budget (`min(64 MiB, largest_device_local_heap / 16)`). Inspect stats via `sulfur_pane_get_render_stats` and `sulfur_window_get_render_stats`.

## 3. Planar & Spatial Drawing, Shapes, Gradients, Clips, Masks, Filters, Text, and Sprites

- **Planar Mappings & Scissor Clips**:
  - `sulfur_graphics_set_orthographic(target, left, right, top, bottom)`, `sulfur_graphics_set_mapping`, `sulfur_graphics_get_mapping`, `sulfur_graphics_apply_transform`, `sulfur_graphics_convert(target, from_space, to_space, pt, &out)` (`GEOMETRY_SPACE`, `PANE_SPACE`, `WINDOW_SPACE`, `FRAMEBUFFER_SPACE`).
  - Rectangular clip: `sulfur_graphics_set_clip` / `sulfur_graphics_get_clip`.
  - Arbitrary vector clip stack: `sulfur_graphics_push_clip_path`, `sulfur_graphics_push_clip_union`, `sulfur_graphics_pop_clip_path`.
- **Reusable Geometry & Polygons**:
  - `sulfur_graphics_geometry_create(gfx, &desc, &geom)` (`position_components` = `2` or `3`; `TRIANGLES`, `TRIANGLE_STRIP`, `LINES`, `LINE_STRIP`, `POINTS`; optional `colors`, `texcoords`, `normals`, `indices`).
  - Concave polygons with holes: `sulfur_graphics_polygon_create(gfx, &poly_desc, &geom)` (contour 0 = outer, contours `1..N-1` = holes; optional `generate_texcoords`).
  - Draw: planar `sulfur_graphics_draw` / `sulfur_graphics_draw_textured`; spatial `sulfur_graphics_draw_spatial`, `sulfur_graphics_draw_spatial_textured`, `sulfur_graphics_draw_spatial_normals`, `sulfur_graphics_draw_spatial_material[_lights]`, `sulfur_graphics_draw_spatial_lit`.
- **2D Vector Primitives, Gradients, Masks & Filters**:
  - Solid: `sulfur_graphics_fill_rect`, `sulfur_graphics_fill_rounded_rect`, `sulfur_graphics_fill_ellipse`, `sulfur_graphics_fill_path`, `sulfur_graphics_stroke_line`, `sulfur_graphics_stroke_rect`, `sulfur_graphics_stroke_path`.
  - Gradients (`LINEAR` / `RADIAL`, `PAD` / `REPEAT` / `REFLECT`): `sulfur_graphics_fill_{rect,ellipse,path}_gradient`, `sulfur_graphics_stroke_path_gradient`.
  - Masking & Effects: `sulfur_graphics_draw_masked` (`ALPHA` / `LUMINANCE`), `sulfur_graphics_draw_pattern_masked`, `sulfur_graphics_apply_filter` (`FLOOD`, `OFFSET`, `GAUSSIAN_BLUR_H/V`, `COLOR_MATRIX`, `COMPONENT_TRANSFER`, `BLEND`, `COMPOSITE`, `MORPHOLOGY`, `CONVOLVE_MATRIX`, `DISPLACEMENT_MAP`, `LIGHTING`).
- **Textures & Silhouette Sprite Meshes**:
  - `sulfur_graphics_texture_create[_from_image]`, partial updates `sulfur_graphics_texture_update[_from_image]` (automatically invalidates panes referencing that texture), `sulfur_graphics_texture_destroy`.
  - KTX2 uploads preserve authored levels and Vulkan image view types. `sulfur_graphics_texture_get_native` borrows the view type and combined image sampler descriptor for Vulkan interop. Graphics applies swizzle through sampled views and normalizes compressed orientation in a Vulkan compute pass.
  - Basis UASTC texture uploads prefer ASTC, followed by BC7 and ETC2. ETC1S texture uploads prefer ETC2. Graphics checks Vulkan format, image shape, and sampling support before uploading and uses RGBA8 when needed.
  - Tight alpha-silhouette meshes: `sulfur_graphics_sprite_geometry_create[_from_image]` / `_from_svg`, `_update[_from_svg]`, `_get_mesh`, `_get_geometry` (borrowed), `_destroy`. Returns `SULFUR_STATUS_INVALID_RANGE` with `*required_vertices` if `settings.max_vertices` is too small.
- **TrueType Fonts & GPU Text**:
  - Default font: `sulfur_graphics_get_default_font(gfx, &borrowed_font)` (do not destroy) or custom `.ttf` in memory: `sulfur_graphics_font_create(gfx, ttf_bytes, len, &font)` / `sulfur_graphics_font_destroy(font)`.
  - Metrics & Draw: `sulfur_graphics_font_get_metrics`, `sulfur_graphics_font_measure`, `sulfur_graphics_font_has_glyph`, `sulfur_graphics_font_text_contours`, `sulfur_graphics_draw_font_text` (`LEFT`/`CENTER`/`RIGHT`, `max_width > 0` ellipsis truncation), or default-font convenience `sulfur_graphics_draw_text` / `sulfur_graphics_text_measure` / `sulfur_graphics_text_baseline`.
  - Supports TrueType `glyf`/`loca` quadratic outlines and Unicode BMP `cmap` format 4 (`U+0000..U+FFFF`), rasterized on Vulkan with 4×4 supersampled coverage. OpenType CFF, WOFF/WOFF2, color fonts, kerning/shaping, and `U+10000+` are unsupported.

### CPU text outlines and spatial text

Use `<sulfur/text.h>` and `//:sulfur_text` for TrueType metrics, contours
and mesh generation without a Graphics context. `sulfur_font_create`
copies font bytes into an owned font. `sulfur_font_cache_resolve` returns
a cache-owned installed font. Release outline arrays with
`sulfur_contours_free_f64`.

Use `sulfur_spatial_text_build` to generate a mesh and per-line layout
from UTF-8 strings, justification and direction options. Release the result
with `sulfur_spatial_text_destroy`. Use the Graphics font and draw APIs for
Vulkan rendering of planar text, or upload the generated spatial mesh.

## 4. Mesh & Format-Independent Scene Rendering (`graphics_mesh.h`, `graphics_scene.h`)

- **Individual Meshes / Occurrences (`//:sulfur_graphics_mesh`)**: `sulfur_graphics_draw_mesh` or camera-relative `sulfur_graphics_draw_scene_mesh(target, gpu_mesh, scene_inst, occ, camera_origin, &draw)`. Opaque/masked sections draw first; blended sections sort back-to-front per mesh by view-space bounds center.
- **Whole-Scene Renderer (`//:sulfur_graphics_scene`)**:
  1. `sulfur_graphics_scene_renderer_create(gfx, scene_inst, &renderer)` (borrows `gfx`, `scene_inst`, and CPU asset resources).
  2. Each frame (before `sulfur_graphics_begin`): evaluate `scene_inst`, then call `sulfur_graphics_scene_renderer_prepare(renderer, deformation_policy)`.
  3. Build camera via `sulfur_graphics_scene_camera_prepare(scene_inst, cam_occ, aspect, &cam)` or fill `cam` manually (`view`, `projection`, FP64 `origin`, `near_plane`, `far_plane`).
  4. Inside an active target frame: call `sulfur_graphics_scene_renderer_draw(renderer, target, &scene_draw)` (optional `draw_background`, `shadow_atlas_size`, `additional_lights`, `fallback_lights`, `tone_map`, `mesh_filter`, global cross-scene back-to-front transparent section sorting).
  5. End frames and invalidate retained panes before `sulfur_graphics_scene_renderer_destroy(renderer)`.

## 5. Native Vulkan Interoperability

This section documents current Vulkan interoperability for maintenance. Under
the [Sulfur Architectural Contract](../../../website/guides/technical-reference.md#architectural-contract),
public rendering capabilities keep Vulkan synchronization inside Sulfur.

1. Borrow handles after first target creation: `sulfur_graphics_get_native(gfx, &native)` (`VkInstance`, `VkPhysicalDevice`, `VkDevice`, `VkQueue`, `queue_family`) and `sulfur_graphics_geometry_get_native(geom, &native_geom)` (`VkBuffer vertices/indices`, stride `36` without normals or `48` with normals at `SULFUR_GRAPHICS_VERTEX_*_OFFSET`).
2. Inline custom Vulkan draws inside an active Sulfur render pass via `sulfur_graphics_draw_native(target, record_cb, user)`:
   - Callback receives `const sulfur_graphics_recording *` (`command_buffer`, `render_pass`, `color_format`, `depth_format`, `extent`, pane `viewport`, clipped `scissor`) inside subpass 0 (1x sample).
   - **Never** end/begin render passes, end/submit the command buffer, or alter attachment image layouts inside `record_cb`.
   - Call `sulfur_graphics_target_wait(target)` after `sulfur_graphics_end` before destroying custom pipelines/buffers used in `record_cb` (and invalidate any retained direct pane first!).

See `examples/window/vulkan_interop.c`, `examples/window/virtual_pane.c`, and `examples/graphics/graphics_demo.c`.

## Managed graphics shaders

Create a `sulfur_graphics_shader` from validated Vulkan SPIR-V after the first
target initializes the Graphics device. Use `sulfur_graphics_draw_shader`
for planar geometry, `sulfur_graphics_draw_spatial_shader` for spatial geometry,
and `sulfur_graphics_draw_post_process` to write a sampled offscreen image into
another target. Programs use the shared 128-byte push block and up to four
sampled textures. Build shader source with Bazel's GLSL compiler and
`spirv-val`. See the README for the push layout and vertex and fragment
interfaces. The managed pipeline uses Sulfur's rectangular clip, Vulkan
render passes, pipeline caching and frame references.

Use `sulfur_graphics_scene_renderer_set_occurrence_shader` with a stable
occurrence ID and a zero-based mesh section to bind a managed geometry shader
in the shared scene renderer. The binding applies to that occurrence when its
assigned mesh and section are present. It covers both sides of split sections.
Pass `NULL` to clear it. Changes affect the next draw without preparing again.
Shader overrides share uploaded geometry and use the authored material for
shadow casting.
