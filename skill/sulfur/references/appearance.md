# Neutral Appearance Descriptions

**Headers**: `<sulfur/appearance.h>`, `<sulfur/mesh.h>`, `<sulfur/scene.h>`
**Bazel Targets**: `//:sulfur_appearance`, `//:sulfur_mesh_types`, `//:sulfur_scene`

Sulfur separates **device-independent appearance descriptions** (`appearance.h`, `mesh.h`, `scene.h`—zero Vulkan handles) from **GPU-backed resources** (`graphics.h`, `graphics_mesh.h`, `graphics_scene.h`—covered in [materials-and-lighting.md](materials-and-lighting.md)). Native code and all format importers (OBJ/MTL, FBX, X3D) translate into these exact shared descriptions—never invent an application-private material or light struct unless application-specific gameplay/simulation data requires it.

## 1. Color Encodings, Channels, Shading Models, and Coverage (`<sulfur/appearance.h>`)

- **`sulfur_color_encoding`**:
  - `SULFUR_COLOR_SRGB` *(default for material RGB factors and light colors)* — components must be finite in `[0, 1]` for surface reflectance (`sulfur_appearance_color_valid`). Graphics decodes sRGB factors to linear light before shading.
  - `SULFUR_COLOR_LINEAR` — scene-linear RGB; surface albedo stays in `[0, 1]`, while emissive colors and light/environment radiance may exceed `1.0` (`>= 0`, finite; validated via `sulfur_light_color_valid`).
- **`sulfur_texture_channel`** (aliased as `sulfur_mesh_map_channel` and `sulfur_graphics_opacity_channel`):
  - `SULFUR_TEXTURE_LUMINANCE` (`0`), `RED`, `GREEN`, `BLUE`, `ALPHA`.
  - Allows packing scalar channels (e.g., glTF/PBR Occlusion in `RED`, Roughness in `GREEN`, Metallic in `BLUE`) into a single `sulfur_image` / `sulfur_graphics_texture`.
- **`sulfur_shading_model`** (aliased as `sulfur_mesh_shading` and `sulfur_graphics_shading_model`):
  - `SULFUR_SHADING_UNLIT` (`SULFUR_MESH_SHADING_UNLIT`) — base color + emission, no normals required.
  - `SULFUR_SHADING_TRADITIONAL` (`SULFUR_MESH_SHADING_SPECULAR`) — ambient + Lambert diffuse + Blinn-Phong specular + emission.
  - `SULFUR_SHADING_LAMBERT` (`SULFUR_MESH_SHADING_DIFFUSE`) — ambient + Lambert diffuse + emission (no specular lobe).
  - `SULFUR_SHADING_PBR` (`SULFUR_MESH_SHADING_PBR`) — metallic-roughness Cook-Torrance (GGX + Smith + Schlick Fresnel) + occlusion + emission + IBL.
- **`sulfur_coverage`** (aliased as `sulfur_mesh_coverage` and `sulfur_graphics_coverage`):
  - `SULFUR_COVERAGE_OPAQUE` — writes solid alpha `1.0`.
  - `SULFUR_COVERAGE_MASKED` — discards fragments with effective alpha `< alpha_cutoff` (in both color and shadow passes!).
  - `SULFUR_COVERAGE_BLENDED` — premultiplied alpha blending; sorted back-to-front with depth test enabled and depth write disabled; skipped in shadow caster passes.
- **2D UV Transforms (`sulfur_texture_transform`)**:
  - `{ scale, offset, center, rotation }` (`rotation` in radians).
  - Evaluates `uv' = offset + center + rotate(scale * (uv - center))`. Validate with `sulfur_texture_transform_valid` and build the 3×3 matrix with `sulfur_texture_transform_matrix`. Mesh and Graphics sampling descriptors carry per-axis `sulfur_texture_wrap` and the separate `flip_v` flag.

## 2. Neutral Mesh Materials and Texture Maps (`<sulfur/mesh.h>`)

Initialize inspectable defaults with:
- `sulfur_mesh_map map = sulfur_mesh_map_default();` (`image = UINT32_MAX`, `scale = {1, 1}`, `value_gain = 1`, `strength = 1`)
- `sulfur_mesh_material mat = sulfur_mesh_material_default(SULFUR_SHADING_PBR);`
- Validate against an asset's `image_count` via `sulfur_mesh_material_validate(&mat, image_count)`.

### Key `sulfur_mesh_material` Fields
- **Common**: `name` (borrowed `const char *`), `diffuse` (base color in PBR), `emissive`, `opacity` (`[0, 1]`), `shading`, `color_encoding`, `coverage` + `coverage_explicit` (when `false`, importers/Graphics may infer `BLENDED` from `< 1` opacity or transparent `diffuse_map`), `alpha_cutoff` (default `0.5f`), `double_sided` + `double_sided_explicit`, `ignore_shadows`.
- **Traditional / Lambert**: `ambient`, `specular`, `shininess` (source Phong exponent, e.g., `[0..1000]`) vs `normalized_shininess` (`[0, 1]`, when `normalized_shininess_explicit == true`, e.g., X3D where exponent = `128 * normalized_shininess`), `ambient_intensity` + `ambient_intensity_explicit`, `ambient_uses_diffuse` (X3D/Lambert convention where ambient scales `diffuse` rather than an independent `Ka`).
- **PBR (`mat.pbr`)**: `metallic` (`0`), `roughness` (`1`), `specular_reflectance` (`0.04` dielectric $F_0$), `emissive_intensity` (`1`), `occlusion` (`1`), `normal_strength` (`1`), `metallic_map`, `roughness_map`, `occlusion_map`, `emissive_map`, `normal_map`.
- **Texture Maps (`sulfur_mesh_map`)**:
  - Slots: `diffuse_map`, `opacity_map`, `bump_map`, `normal_map` (takes precedence over `bump_map` when both enabled), `ambient_map`, `specular_map`, `shininess_map`, `emissive_map`, `displacement_map` *(metadata only—GPU displacement not implemented)*, `reflection_maps[SULFUR_MESH_REFLECTION_COUNT]` (`SPHERE` or 6 `CUBE_*` faces).
  - Options bitmask (`sulfur_mesh_map_option`): `VALUE_RANGE` (`value_base + value_gain * sample`, invalid on RGB normal maps), `STRENGTH`, `NEAREST_U`, `NEAREST_V`, `REQUEST_RESOLUTION`, plus `clamp` (`false` = repeat, `true` = clamp-to-edge) and `flip_v`.

## 3. Neutral Light, Shadow, and Environment Descriptions (`<sulfur/appearance.h>`, `<sulfur/scene.h>`)

### Light Types and Profiles
- Initialize defaults via `sulfur_scene_light_default(type)` and validate via `sulfur_scene_light_validate(&light)` / `sulfur_light_profile_validate(type, &profile)`.
- `sulfur_light_type`: `AMBIENT`, `DIRECTIONAL`, `POINT`, `SPOT`, `AREA` (`RECTANGLE`, `DISK`, `SPHERE`), `ENVIRONMENT`, `UNSUPPORTED`.
- `sulfur_light_attenuation`:
  - `SULFUR_LIGHT_INVERSE_SQUARE` *(default: legacy uses `max(d, minimum_distance)` with default min `1` attenuation unit; physical units use a tiny safety floor)*
  - `SULFUR_LIGHT_CONSTANT`, `SULFUR_LIGHT_INVERSE_LINEAR`, `SULFUR_LIGHT_INVERSE_CUBIC`
  - `SULFUR_LIGHT_POLYNOMIAL` — `1 / max(1, c + l*d + q*d^2)` using `profile.coefficients = {c, l, q}` (X3D model)
  - `SULFUR_LIGHT_SMOOTH_INVERSE_SQUARE` — inverse square windowed by `max(0, 1 - (d / range)^4)` (glTF model)
- `sulfur_spot_falloff`: `SULFUR_SPOT_SMOOTH_COSINE` *(default smoothstep in cosine)*, `SULFUR_SPOT_LINEAR_ANGLE` (X3D), `SULFUR_SPOT_SQUARED_COSINE` (glTF). Cone angles `inner_cone <= outer_cone` are **half-angles in radians** in `[0, π/2]`.
- `sulfur_light_intensity_unit`: `LEGACY`, `RADIANCE` (area), `RADIANT` / `CANDELA` (punctual), `IRRADIANCE` / `LUX` (directional). **`WATT` and `LUMEN` return `SULFUR_STATUS_UNSUPPORTED`** because converting total power/flux requires source geometry/spectral calibration.
- `sulfur_light_ambient_mode`: `RELATIVE` (default) vs `INDEPENDENT` (`profile.ambient` contributes on directional/point/spot lights even when direct `intensity == 0`, matching X3D).
- `sulfur_light_shadow`: `{ requested, resolution, filter_radius, intensity, depth_bias, normal_bias, distance, near_plane, far_plane, filter (HARD|PCF), update (EVERY_FRAME|WHEN_INVALIDATED|MANUAL) }` (`sulfur_light_shadow_validate`).

### Environment Descriptions
- `sulfur_environment_source`: `type` (`UNIFORM`, `PROCEDURAL`, `PANORAMA`, `CUBEMAP`, `SPHERE`, `PREPARED`), `encoding` (`RGBA8_SRGB` or `RGBA32F_LINEAR`), `pixels`/`byte_count`/`width`/`height` or borrowed `image`, procedural `color`/`ground`/`sun_color`/`sun_direction`/`sun_exponent`. Validate with `sulfur_environment_source_validate`.
- `sulfur_environment_quality`: `face_size` (default `128`), `diffuse_size` (default `16`), `diffuse_samples` (`128`), `specular_samples` (`128`), `max_gpu_bytes`, `max_sample_evaluations` (default `100,000,000`). Resolve zeros via `sulfur_environment_resolve_quality` and validate via `sulfur_environment_validate_quality`.
- `sulfur_environment_settings`: `sulfur_environment_default_settings()` -> `orientation` (`mat3f`), `color` tint, `intensity`, `diffuse_intensity`, `specular_intensity`, `background_intensity`, `background_visible`, `include_ambient`, `background_map` (`RADIANCE`, `IRRADIANCE`, `SPECULAR`), `background_roughness`.
- Scene wrapper: `sulfur_scene_environment_default(&source)` -> `sulfur_scene_set_environment` / `sulfur_scene_instance_set_environment`.
- `SULFUR_ENVIRONMENT_BACKDROP` uses `sulfur_environment_backdrop` for sky
  and ground color stops, optional face textures and transparency. Use
  `sulfur_fog` for linear or exponential distance attenuation. Scene
  resolves active backdrop and fog state for Graphics.

## 4. Shared Scene Material Tables and Overrides

- Register shared materials on a native `sulfur_scene` via `sulfur_scene_add_material(scene, &mat, images, image_count, &mat_idx)` and map mesh material slots via `sulfur_scene_mesh.shared_materials[]` (or use `asset->materials` directly as FBX does).
- On a `sulfur_scene_instance`:
  - `sulfur_scene_instance_set_shared_material(inst, mat_idx, &override_or_null)` updates every mesh/occurrence referencing that shared material on `inst`!
  - `sulfur_scene_instance_set_occurrence_material(inst, occ, section, &override_or_null)` overrides one occurrence section.
  - `sulfur_scene_instance_resolve_material[_at_revision]` returns the effective `const sulfur_mesh_material *` (valid until the next material edit or reset).
