# glTF and GLB materials

This guide records a glTF implementation phase. See the [current generic Scene API workflow](technical-reference.md#format-independent-scene-documents) for application loading and SDK dependencies.

Use `sulfur_model_load_file` or `sulfur_model_load_memory` to load the selected
scene. Create a `sulfur_scene_instance` from `sulfur_model_get_scene` and draw it
with `sulfur_graphics_scene_renderer`. Meshes preserve source material indices
and use the Scene's shared material table. Scene instances retain the native
asset and can independently override materials. Standalone
`sulfur_gltf_build_mesh` results share the same immutable source materials,
textures and images and may outlive their document.

Core PNG and JPEG images may come from a relative resource, a data URI, or
the exact byte range of a buffer view in an external buffer or GLB. The
loader uses the same resolver, approved root, byte limits, cancellation
callback and deadline for external buffers and images. A document decodes
each core image declaration once. Use `sulfur_gltf_get_image` to inspect the
borrowed decoded image, authored source and MIME type, and any resolved and
effective locations while the document is alive.

The glTF configuration defaults to 4,096 image declarations, 64 MiB of source
bytes per image, 128 MiB decoded per image, 256 MiB aggregate decoded bytes,
and 8,192 pixels per dimension. The common Asset limits further constrain
requests, embedded and external bytes, retained memory and temporary decoder
allocations. Zero selects the corresponding default. If the application
provides a blocking resolver, the resolver controls cancellation during its
own work.

## Native materials and textures

1. Create or decode a `sulfur_image` and place it in a `sulfur_mesh_image`
   table. Give each `sulfur_texture_resource` its image table index and an
   independent `sulfur_texture_sampler`. A single image can support several
   texture resources with different sampling properties.
2. Initialize a `sulfur_mesh_material` with `sulfur_mesh_material_default`.
   Attach the immutable texture resource to each property with
   `sulfur_mesh_map_set_texture`. Each binding can select a coordinate set,
   channel, transform or value range. Keep borrowed texture resources and
   decoded images alive for CPU models that reference them.
3. Supply UV set zero through `texcoords` and additional sets through
   `sulfur_mesh_attribute_set`. Supply a numeric set with `texcoord_set` or,
   for named associations, `texcoord_name`. A shared native Scene or Mesh
   may adopt lifetime control for a material inventory through
   `sulfur_scene_share_materials` or `sulfur_mesh_share_materials`. An accepted
   release callback runs when the owner is destroyed. Scene instance
   overrides remain available with shared or locally registered materials.
4. For direct Graphics, pass additional coordinate sets and optional
   handed tangents in `sulfur_graphics_geometry_desc`, and create a sampled
   image with `sulfur_graphics_texture_create_material`. Request mipmaps
   for minification and numeric mipmaps for sRGB images used in mipmapped
   numeric bindings. Use `sulfur_graphics_map_sampling` to select a sampler
   and UV set for each binding. GPU images and samplers have Graphics
   lifetimes and are retained by recorded draws as appropriate.

Samplers support clamp-to-edge, repeat and mirrored repeat on each axis,
independent nearest or linear minification and magnification, and optional
nearest or linear mip selection. glTF defaults to repeat on both axes and
automatic linear filtering with linear mip selection. Vulkan generates
mipmaps when requested. Sampling an sRGB image decodes RGB to linear light,
with alpha kept linear. Numeric channels sample unmodified source values.
Mipmapped numeric sampling can require a separate UNORM mip chain. Standalone
2D, UI and SVG texture creation uses the existing one-level path.

## Material behavior

glTF base color multiplies the authored factor, the texture, and linear
vertex color. Metallic uses blue and roughness uses green from a packed
metallic-roughness map. Occlusion mixes one with the red channel according
to strength and applies to indirect illumination. Emissive multiplies
linear texture RGB by the authored factor. Normal textures are linear data
and scale tangent-space X and Y before normalization. Authored or generated
tangents supply the frame for static and deformed meshes. Deformation
preserves tangent handedness and the selected UV set.

`OPAQUE` forces coverage to one even with source alpha. `MASK` keeps fragments
at or above cutoff and writes opaque coverage, including when rendering
masked shadows. A cutoff above one discards the surface. `BLEND` uses the
existing Scene depth and section ordering. Ordering is by section and
transformed occurrence, so intersecting blended triangles can still show
ordering artifacts. Double-sided surfaces use the reverse lighting frame on
the back. Points and lines can render their applicable base appearance
without triangle lighting.

`KHR_texture_transform` selects a per-binding UV offset, rotation about
the origin and scale, with an optional coordinate-set override.
`KHR_materials_unlit` uses base factor, texture, vertex color and coverage
independently of lights and emissive lighting. Required or optional
declarations of these extensions are recognized.
`KHR_materials_emissive_strength` maps to the shared PBR
`emissive_intensity`. Its finite, nonnegative multiplier defaults to
`1.0` and scales the linear emissive factor and sampled emissive texture
before tone mapping. HDR targets retain emission above `1.0`. glTF
disallows combining the extension with `KHR_materials_unlit` on one
material.

`KHR_materials_ior` sets the normal-incidence dielectric reflectance in
the shared PBR material. The default IOR is `1.5` and gives reflectance
`0.04`. Values of at least `1.0` use the dielectric Fresnel response
at an air interface. Zero selects the glTF compatibility mode with
full dielectric Fresnel reflection at every angle. This extension
controls surface reflection. Refraction through transparent materials
requires separate transmission or volume support.

`KHR_materials_specular`, `KHR_materials_clearcoat`,
`KHR_materials_sheen`, and `KHR_materials_anisotropy` use the same
`sulfur_pbr_layers` description in Mesh and direct Graphics. Layer textures
share the normal sampler, UV transform, resource lifetime, and material variant
paths. Layer map slots carry fixed channel meanings.

| Layer | Factors and texture channels |
| --- | --- |
| Specular | Strength multiplies texture alpha. Color multiplies sRGB texture RGB and scales dielectric reflectance from IOR. Defaults are strength one and white color. Set `specular_enabled` to supply native factors. |
| Clearcoat | Weight uses red and roughness uses green. An independent linear normal map supplies the coat orientation. The coat attenuates the base layers and emission by its dielectric Fresnel response. |
| Sheen | Color uses sRGB RGB and roughness uses alpha. Charlie distribution and directional albedo control the sheen and the underlying reflection. Environment lighting approximates the sheen with the shared prefiltered environment. |
| Anisotropy | The texture's linear red and green encode the tangent-space direction and blue scales its strength. Rotation is counterclockwise in radians. Lighting uses anisotropic GGX and environment lighting approximates its reflection direction with a bent normal. |

Clearcoat, sheen, and anisotropy default to zero contribution. Direct and area
lights evaluate the layers in the same shader. Layer textures require Vulkan
limits of at least 23 combined image samplers and sampled images across the
material and environment bindings. Untextured layers use the baseline descriptor
layout when the device provides fewer slots.

`EXT_texture_webp` uses
the shared WebP decoder. `KHR_texture_basisu` uses the shared KTX2 decoder
for ETC1S with BasisLZ and UASTC LDR without supercompression. Graphics
selects BC7 blocks when available and supported by the device and sampler.
RGBA8 is the portable representation and supports generating missing mip
levels from a single authored level. An unsupported optional compressed
texture can use an authored core image fallback. Blit and storage-buffer
capabilities are checked on the selected Vulkan device.

### Optical materials

Native Mesh and direct Graphics share `sulfur_pbr_layers.optics`. The
glTF adapter translates these extensions into that description and uses the
existing image, sampler, UV transform, and material variant paths.

| Extension | Shared properties and glTF texture channels |
| --- | --- |
| `KHR_materials_transmission` | Transmission is a fraction of the light entering the surface. The linear red channel multiplies the factor. Coverage retains its authored alpha mode. |
| `KHR_materials_volume` | The linear green channel multiplies thickness in mesh units. The renderer applies the model transform to the path and measures absorption against the attenuation distance in world units. The attenuation color is linear RGB. Zero native attenuation distance or positive infinity disables absorption. |
| `KHR_materials_iridescence` | The linear red channel multiplies film strength. The linear green channel interpolates from minimum to maximum film thickness in nanometers. A missing thickness texture selects the maximum. |
| `KHR_materials_dispersion` | Dispersion is 20 divided by the Abbe number. Zero disables dispersion. Each RGB channel uses its own refractive index for nonzero volume thickness. |

Mesh and Graphics initialize the shared defaults from
`sulfur_pbr_optics_default()`. The default film thickness ranges from 100 to
400 nm, and the attenuation color is white. A zero native bulk or film IOR
selects 1.5 or 1.3, respectively. An authored
bulk IOR also determines the normal-incidence dielectric reflectance. An
explicit zero glTF IOR keeps the glTF compatibility behavior described above.

The Graphics Mesh and Scene renderers draw opaque and masked surfaces first.
The renderer orders consecutive transmissive and alpha-blended material draws
per pixel. A depth pass records the nearest contributing fragment
of each draw, with separate back and front faces for double-sided glass.
The renderer sorts those depths back to front, and each layer samples the
accumulated color from earlier layers. Multiple fragments with the same
face orientation in a single draw still share one depth entry. The depth buffer
for ordering is subject to the device storage-buffer range and target memory
budget. Direct Graphics commands preserve explicit compositing and callback
boundaries.

Vulkan uses a floating-point background for transmission. Single-view captures
using built-in draws can widen to include the projected bounds of off-viewport
geometry, including instanced geometry. Near the capture edge, transmitted color
blends smoothly into the bound environment or an authored sky. When prefiltered
environment mip levels are available, the renderer selects them using surface
roughness and the refractive index. Refraction remains a projected approximation
where geometry is hidden or outside the camera's depth range.

Optical frames with ordered depth passes or external rendering commands use
a floating-point working target and present the composition once. Native draw
callbacks are called once and receive the render pass and attachment formats
of the working target. Managed shaders write to the same working target. On
standard targets this path applies the first transmissive draw's exposure and
tone map at presentation. Frames using background replay apply exposure and
tone mapping at each transmissive draw.

Graphics selects a layout that fits the device's limits. With 16 samplers and
sampled images, materials can combine optical maps with other PBR layer maps.
The renderer packs layer texels into a device buffer and evaluates their UV and
sampling settings in the material shader. This path supports up to 16 distinct
additional UV sets per draw and is subject to the device storage-buffer range
and target memory budget. Thin-film interference uses three representative
wavelengths.

Native and imported optical materials use the same Vulkan implementation.
Format-specific adapters supply optical properties only when the source
format defines them.

### Runtime material variants

`KHR_materials_variants` is available for glTF and GLB. Read the variant
names from `sulfur_scene_asset.material_variants` and select an index with
`sulfur_scene_instance_set_material_variant`. Use `UINT32_MAX` to return
to authored materials. A primitive without a mapping for the selected
variant keeps its authored material. Each Scene instance has its own
selection. Explicit occurrence and definition material overrides take
precedence, and shared material edits apply to the resolved material.

Native Scene builders can use `sulfur_scene_set_material_variants` after
adding the referenced meshes and shared materials and before sealing the
asset. Each binding identifies a mesh, its section, and a shared material.
Scene copies the names and bindings. For a caller-authored flat asset
with borrowed bindings, each variant's bindings must be ordered by mesh
and section. Use `sulfur_scene_instance_resolve_material` to inspect the
material that will be drawn.

`sulfur_scene_asset` and `sulfur_gltf_info` grew with the variant tables.
Recompile SDK consumers against the updated public headers.

## API and distribution inventory

| Identifiers | Owner and installed library | Consumers and verification |
| --- | --- | --- |
| `sulfur_texture_sampler`, `sulfur_texture_filter`, `sulfur_texture_resource`, `sulfur_texture_sampler_valid`, `SULFUR_TEXTURE_WRAP_MIRRORED_REPEAT` | Public Appearance in `libsulfur-scene` | Native Mesh and Graphics, glTF, FBX, X3D and OBJ |
| `sulfur_mesh_map_set_texture`, `sulfur_mesh_share_materials`, `sulfur_mesh_asset_get_named_texcoords`, `sulfur_mesh_material_validate_texcoords` | Public Mesh in `libsulfur-scene` | Scene overrides, native material construction, FBX and X3D UV bindings, glTF mesh conversion |
| `sulfur_scene_share_materials` | Public Scene in `libsulfur-scene` | Model's shared material inventory and native Scene construction |
| `sulfur_gltf_image_info`, `sulfur_gltf_get_image` and the five `sulfur_gltf_config` image limit fields | Public Format in `libsulfur-format-model` | Image inspection, configurable loading and data URI tests |
| `sulfur_graphics_texture_create_material`, extended `sulfur_graphics_geometry_desc` and `sulfur_graphics_map_sampling` | Public Graphics in `libsulfur-graphics` | Native Vulkan sampling, texture replacement and Scene renderer |
| `asset_external_uri`, `asset_image_decode_texture`, `asset_image_source_components` | Internal Asset and Image in `libsulfur-core` | Shared URI acquisition for glTF buffers and images, Image decoder reuse, X3D source components |
| `graphics_material_sampler`, `graphics_material_attributes`, `graphics_material_uv_offset`, `graphics_texture_record_upload`, `graphics_texture_generate_mips` | Internal Graphics | Vulkan sampler cache, UV selection, tangent storage, layout transitions and mip generation |

Public structure layouts changed across Appearance consumers, Mesh, Scene,
Graphics and glTF configuration. The Linux SDK uses SONAME major 1 for
these interfaces. Recompile consumers against the corresponding headers and
relink existing static executables. Existing source initializations that
specify members by name can omit new optional fields.

Specifications. [glTF 2.0](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html),
[KHR_texture_transform](https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_texture_transform),
[KHR_materials_unlit](https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_materials_unlit),
and [Vulkan samplers](https://docs.vulkan.org/spec/latest/chapters/samplers.html).

## Phase 3 integration evidence

| Roadmap item | Shared work and caller changes | Verification |
| --- | --- | --- |
| 11. Images | Moved the glTF buffer URI policy into Asset and reused it for images. Moved X3D's encoded-component inspection into Image. OBJ, FBX and X3D share decoded-byte accounting and the existing alpha inspection. | glTF tests cover PNG and JPEG data URIs, external PNG and buffer-view acquisition, GLB bytes, MIME mismatches, limits, cancellation and resolver release. |
| 12. Texture and sampler | Cached Vulkan samplers by effective state, shared decoded image identity, and added sRGB/UNORM mip generation. X3D translates TextureProperties. FBX uses independent wrap axes and OBJ maps its MTL clamp option to the shared sampler. | Native readback verifies texture replacement and sampler reuse. The GLB readback fixture exercises all six minification modes and checks sampled mip pixels against base-level aliasing. |
| 13. Coordinate selection | Reused the Phase 2 mesh attribute sets. Graphics passes binding-selected UVs through a storage buffer and the existing material shaders. Removed FBX's section-wide UV selection. X3D resolves authored coordinate names through Mesh. | Native readback selects set 6. GLB readback selects set 4 and rejects a primitive with a missing binding set. Existing mesh, FBX and X3D regressions cover attribute retention and remapping. |
| 14. PBR | Reuses the existing metallic-roughness lighting and shared normal generation. glTF translates packed channels, color encodings, linear vertex factors, strength and emissive properties. | GLB tests inspect packed channel associations and check emissive output, source sample preservation and the visible effect of authored tangent handedness. |
| 15. Coverage | Reuses the alpha, depth, shadow and section ordering paths. The shared validator accepts nonnegative cutoffs above one. glTF sections follow their effective material's sidedness. | Vulkan tests read back opaque, masked and blended materials, including an invisible cutoff above one and a mirrored placement. Existing shadow and lighting suites exercise the common path. |
| 16. Transformations | Reuses Appearance's affine transform and combines an applicable X3D appearance transform with the binding's transform. X3D runtime updates remain occurrence-scoped. | GLB readback covers rotation, offset, negative scale and a UV override. Native readback covers a centered transform. |
| 17. Unlit | Reuses the shared unlit shader and material bridge. The adapter keeps lighting-related PBR properties out of unlit materials and permits applicable base appearance on points and lines. | Required and optional declarations render the same pixels. Unlit readback is independent of a change in scene lighting. |

New implementation files contain 267 lines for the glTF image adapter, 290
for the glTF material adapter, 275 for Graphics material resources, and
139 for the shared material sampling shader.

The material texture benchmark runs in the existing lighting benchmark.

```bash
bazel run //benchmarks:lighting_bench -- --material-textures /path/to/image.png
```

A 63 × 47 checker on the software Vulkan device used 11,844 decoded pixel
bytes and took 0.189 ms for median file load and decode. Mesh allocation was
168 bytes untextured, 12,456 bytes with a base-level texture, and 17,320 bytes
with mipmaps. Median mesh upload was 0.013, 0.060, and 0.527 ms respectively.
Median CPU draw recording was 0.001 ms in each case. Frame preparation,
submission and wait together took 0.291, 0.215, and 0.231 ms respectively.
Upload includes allocation and synchronization. Frame preparation includes
descriptor work. These timings describe the fixture and software device.

The existing shared-appearance benchmark used 192 materials, 384 mesh and
light occurrences, and 24 draws per frame. The sampled optimized builds
measured 1.451 ms median frames before the change and 1.356 ms after it.
Initial Scene and material preparation went from 0.607 to 1.407 ms.
Material updates went from 0.134 to 0.715 ms per benchmark iteration, and
reported host Scene allocation went from 774,768 to 1,113,456 bytes.
Mesh device bytes and upload buffer allocations matched in the two runs.

The full Bazel build passed. The optimized suite passed 57 of 58 targets,
including the Math architecture audit, HTTP, OBJ/MTL, FBX, X3D lighting and
materials, PNG, JPEG, SVG, native Graphics, UI and offscreen visual examples.
The Math integration executable failed its execution-path expectation when
the adaptive scheduler chose native-multi RK4. The cached pre-change
executable reproduced that failure in standalone execution.

The glTF unit tests passed under AddressSanitizer, UndefinedBehaviorSanitizer,
and standalone LeakSanitizer. Render verification used Vulkan with llvmpipe
and inspected pixels. The environment lacked an isolated Wayland compositor
and the Khronos validation layer, so verification covers offscreen rendering
and build-time SPIR-V validation.

The staged Linux SDK passed inventory validation with 20 regular archives,
20 ELF libraries, and 73 Sulfur headers. External consumers linked and ran
with modular shared, modular static, monolithic shared, and monolithic
static linkage.
