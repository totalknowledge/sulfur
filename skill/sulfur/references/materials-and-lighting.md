# GPU Materials, Lighting, Shadows, and HDR

**Headers**: `<sulfur/graphics.h>`, `<sulfur/graphics_mesh.h>`, `<sulfur/graphics_scene.h>`
**Bazel Targets**: `//:sulfur_graphics`, `//:sulfur_graphics_mesh`, `//:sulfur_graphics_scene`

See [appearance.md](appearance.md) for device-independent descriptions (`sulfur_mesh_material`, `sulfur_scene_light`, `sulfur_environment_*`). This reference covers GPU material resources, direct & scene lighting, area emitters, IBL environments, shadow atlases, and HDR/tone mapping.

## 1. Direct Graphics Materials (`<sulfur/graphics.h>`)

### Traditional, Lambert, and Unlit (`sulfur_graphics_material`)
- Initialize with `sulfur_graphics_material_init(&mat, SULFUR_GRAPHICS_SHADING_{TRADITIONAL,LAMBERT,UNLIT})` and validate with `sulfur_graphics_material_validate(&mat)`.
- Supports `diffuse`, `emissive`, `opacity`, `alpha_cutoff`, `coverage` (`OPAQUE`, `MASKED`, `BLENDED`), `double_sided`, `color_encoding`, `diffuse_map`, `opacity_map` (`opacity_channel`), `emissive_map`, `bump_map` (`bump_strength`), optional per-material `reflection_environment`, and `properties.traditional` (`specular`, `ambient_intensity`, `shininess` or explicit `specular_exponent`, `ambient_color`, `ambient_map`, `specular_map`, `shininess_map`, `normal_map`, `normal_strength`).
- Draw calls:
  - Single legacy directional light: `sulfur_graphics_draw_spatial_material`
  - Up to **64** lights (`AMBIENT`, `DIRECTIONAL`, `POINT`, `SPOT`, `AREA`): `sulfur_graphics_draw_spatial_material_lights`

### PBR and Unified Lit Pipeline (`sulfur_graphics_lit_material`)
- Initialize with `sulfur_graphics_lit_material_init(&lit, SULFUR_GRAPHICS_SHADING_{PBR,TRADITIONAL,LAMBERT,UNLIT})` and validate with `sulfur_graphics_lit_material_validate(&lit)`.
- PBR defaults: white opaque dielectric, `metallic = 0`, `roughness = 1`, `specular_reflectance = 0.04`, `occlusion = 1`, `normal_strength = 1`, `emissive_intensity = 1`, `receive_shadows = true`.
- Packed ORM textures: bind the same `sulfur_graphics_texture *` to `occlusion_map`, `roughness_map`, and `metallic_map` with `RED`, `GREEN`, and `BLUE` channels and scalar factors `1.0f`—Graphics samples numerical maps linearly without sRGB decoding while base color and emissive maps decode sRGB.
- Tangent-space normal maps (`normal_map`): the fragment shader reconstructs tangent frames from screen-space derivatives and transformed UVs (or uses uploaded mesh tangents on `sulfur_graphics_mesh`), scaling lateral XY by `normal_strength`. When `normal_map` is active, it takes precedence over `bump_map`.
- Draw with full lighting, IBL, shadows, exposure, and tone mapping via `sulfur_graphics_draw_spatial_lit(target, geom, &lit, &lighting, model, view, proj, depth)`.

## 2. Shared GPU Mesh Materials and Occurrence Variants (`<sulfur/graphics_mesh.h>`)

When rendering `sulfur_mesh_asset` via `sulfur_graphics_mesh`:
- **Upload once**: `sulfur_graphics_mesh_create(gfx, asset, &mesh)` allocates one vertex buffer, one index buffer, and deduplicates `sulfur_image` uploads across maps/materials.
- **Share textures across separate meshes**: `sulfur_graphics_mesh_create_with_shared_images(owner_mesh, second_asset, &second_mesh)` reuses `owner_mesh`'s Vulkan image allocations when image tables match.
- **Lightweight Material Variants** (zero geometry or texture duplication—borrows base `mesh` buffers & images!):
  - Explicit section indices: `sulfur_graphics_mesh_create_material_variant(base_mesh, asset, section_mats, section_count, &variant)`
  - Scene occurrence override variant: `sulfur_graphics_mesh_create_occurrence_variant(base_mesh, instance, occ, &variant)` (sets `*variant = NULL` when the occurrence matches `base_mesh` so no extra object is needed!). Refresh on `sulfur_scene_instance_material_revision` change via `sulfur_graphics_mesh_update_occurrence_variant(variant, instance, occ)`.
  - **Destruction order**: Always destroy all variants (`sulfur_graphics_mesh_destroy(variant)`) **before** destroying `base_mesh`!
- **Automatic Scene Management**: `sulfur_graphics_scene_renderer` (`//:sulfur_graphics_scene`) caches meshes, deduplicates textures across meshes, and creates/updates occurrence material variants automatically!

## 3. Direct, Area, and Scoped Scene Lighting

- **Limit**: Up to **64** `sulfur_graphics_light` entries per draw (`disabled` entries skipped; validate individual descriptors with `sulfur_graphics_light_validate`).
- **Directions & Cones**: Directional and spot `direction` vectors point **along light emission** (from source into scene). Spot `inner_cone` and `outer_cone` are half-angles in radians (`0 <= inner <= outer <= π/2`).
- **Area Lights (`SULFUR_GRAPHICS_LIGHT_AREA`)**:
  - Supported shapes (`sulfur_graphics_area_shape`):
    - `SULFUR_GRAPHICS_AREA_RECTANGLE` (`width`, `height`, `direction` normal, `up` roll, optional `area_double_sided`)
    - `SULFUR_GRAPHICS_AREA_DISK` (`radius`, `direction` normal, optional `area_double_sided`)
    - `SULFUR_GRAPHICS_AREA_SPHERE` (`radius`; outward radial emission, or inward when `area_double_sided == true`)
  - Sampled solid-angle / equal-area integration (`area_samples` in `{4, 16, 64, 256}`; `0` selects `16`). LTC lookup tables are not used; all shapes use the sampled integrator.
  - **Limitation**: Area lights **cannot** cast shadows (`sulfur_graphics_shadow_views` returns `SULFUR_STATUS_UNSUPPORTED` for area lights), though they freely coexist in the same draw with shadowed directional/point/spot lights.
- **Scene Light Bridge (`<sulfur/graphics_mesh.h>`)**:
  - Resolve one light: `sulfur_graphics_scene_light_prepare(instance, light_occ, recipient, camera_origin, &out_light)`
  - Resolve all applicable scoped lights for `recipient` (`UINT32_MAX` = global): `sulfur_graphics_scene_lights(...)` or cached `sulfur_graphics_scene_lights_update(instance, recipient, camera_origin, &cache)` (free `cache.lights` and `cache.prepared` with `free()` when tearing down custom loops).

## 4. Image-Based Environmental Lighting (`sulfur_graphics_environment`)

- **Supported Sources (`sulfur_graphics_environment_source`)**:
  1. `SULFUR_GRAPHICS_ENVIRONMENT_UNIFORM` (`color`)
  2. `SULFUR_GRAPHICS_ENVIRONMENT_PROCEDURAL` (sky `color`, `ground`, `sun_color`, `sun_direction`, `sun_exponent`)
  3. `SULFUR_GRAPHICS_ENVIRONMENT_PANORAMA` (equirectangular `pixels`, `sulfur_image *`, or existing `sulfur_graphics_texture *`; `+Y` top, `+X` center equator)
  4. `SULFUR_GRAPHICS_ENVIRONMENT_CUBEMAP` (six contiguous square faces in `+X, −X, +Y, −Y, +Z, −Z` order, a decoded KTX2 cube image, or an uploaded cube texture). The source may be released after synchronous preprocessing completes.
  5. `SULFUR_GRAPHICS_ENVIRONMENT_SPHERE` (mirror-ball projection)
- **GPU Preprocessing**: `sulfur_graphics_environment_create(gfx, &source, &quality, &env)` runs Vulkan compute shaders to build a mipmapped RGBA32F radiance cubemap, cosine irradiance cubemap, GGX specular cubemap, and a context-shared split-sum BRDF LUT (`sulfur_graphics_environment_get_stats`). Regenerate on source change with `sulfur_graphics_environment_replace`; destroy with `sulfur_graphics_environment_destroy` after frames/panes using it finish.
- **Usage**:
  - Optional skybox/background pass (no depth test/write; draw *before* opaque geometry): `sulfur_graphics_draw_environment(target, env, &settings, view, proj, exposure_ev, tone_map)`.
  - Surface IBL: set `lighting.environment_map = env` and `lighting.environment_settings = &settings` (or use Scene helpers `sulfur_graphics_scene_environment_{create,replace,lighting}`). Note: explicit `AMBIENT` lights are suppressed when IBL `diffuse_intensity > 0` unless `settings.include_ambient = true`.

## 5. Shadow Rendering (`sulfur_graphics_shadow_*`)

1. **Create Depth Atlas**: `sulfur_graphics_shadow_atlas_create(gfx, width, height, max_bytes, &atlas_target)` (`0` `max_bytes` = device limit; query via `sulfur_graphics_shadow_atlas_memory`).
2. **Generate Views (`sulfur_graphics_shadow_views`)**:
   - **Directional**: 1 orthographic view from `sulfur_graphics_shadow_bounds`, or `1..6` texel-snapped cascades from `sulfur_graphics_shadow_camera`!
   - **Point**: `6` perspective cube views (`+X, −X, +Y, −Y, +Z, −Z`; requires positive `range`, `shadow_far`, or `shadow_distance`).
   - **Spot**: `1` perspective view derived from `outer_cone`.
   - Assign `light.first_shadow_view` and `light.shadow_view_count` to its slice of the view array.
3. **Pack Regions**: `sulfur_graphics_shadow_pack(atlas_w, atlas_h, views, total_views)`.
4. **Render Depth Pass** (*outside* the receiver target's active frame!):
   - Gather casters (`sulfur_graphics_shadow_caster` or `sulfur_graphics_mesh_shadow_casters`—opaque and alpha-masked triangles cast; blended sections are skipped).
   - Call `sulfur_graphics_shadow_render(atlas_target, views, total_views, casters, caster_count)`.
   - Update policies (`SULFUR_GRAPHICS_SHADOW_{EVERY_FRAME,WHEN_INVALIDATED,MANUAL}`): `WHEN_INVALIDATED` skips cached views whose casters/transforms/masks/projections haven't changed; call `sulfur_graphics_shadow_invalidate(atlas_target, optional_region)` for `MANUAL` views.
5. **Bind to Receivers**: Obtain borrowed atlas texture via `sulfur_graphics_target_get_texture(atlas_target, &atlas_tex)` and pass `shadow_atlas`, `shadow_views`, and `shadow_view_count` in `sulfur_graphics_lighting`. Supports `SULFUR_GRAPHICS_SHADOW_HARD` and `SULFUR_GRAPHICS_SHADOW_PCF` (`shadow_filter_radius` up to `8` texels).

## 6. Exposure, Tone Mapping, and Optional HDR Targets

- Standard targets support per-draw `exposure_ev` ($\text{scale} = 2^{\text{EV}}$) and `sulfur_graphics_tone_map` (`NONE`, `REINHARD`, `ACES`) on opaque/masked lit draws.
- **Transparent HDR Scenes**: Create a linear `RGBA32F` target via `sulfur_graphics_offscreen_target_create_hdr(gfx, w, h, &hdr_target)` (requires device RGBA32F color-attachment blend + linear filter support), render all opaque + blended geometry with `SULFUR_GRAPHICS_TONE_MAP_NONE`, grab `sulfur_graphics_target_get_texture(hdr_target, &hdr_tex)`, and composite into the final target once with `sulfur_graphics_draw_tone_mapped(final_target, x, y, w, h, hdr_tex, filter, exposure_ev, tone_map)`.

See `examples/graphics/geometry_materials.c`, `examples/graphics/geometry_lighting.c`, and `examples/graphics/geometry_shadows.c`.

### Custom section shaders

Use `sulfur_graphics_mesh_set_section_shader` to bind a managed shader
material to an uploaded Graphics mesh section. Scene material variants can
inherit a base mesh's Graphics binding. A custom shader implements its own
surface shading, while the section's existing coverage controls scheduling.
The binding retains the program and borrows the textures. Remove the binding
and invalidate retained panes before releasing the program.
