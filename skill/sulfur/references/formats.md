# Resource Loading and Media

## Load by capability

Pass a local path, `file:` or HTTP(S) URL, `data:` URI, or registered provider URI where supported. A script location must have a recognized language suffix. Use memory loading when the bytes are already available.

| Resource | Location operation | Memory operation | Public header |
| --- | --- | --- | --- |
| Scene | `sulfur_scene_load` | `sulfur_scene_document_load_memory` | `<sulfur/format/scene_document.h>` |
| Raster or vector artwork | `sulfur_visual_load` | `sulfur_visual_load_memory` | `<sulfur/format.h>` |
| Encoded audio | `sulfur_audio_load` | `sulfur_audio_load_memory` | `<sulfur/format/audio.h>` |
| Encoded video | `sulfur_video_load` | `sulfur_video_load_memory` | `<sulfur/video_playback.h>` |
| Script | `sulfur_embed_load` | `sulfur_embed_load_memory` | `<sulfur/embed.h>` |
| Font | `sulfur_font_load` | `sulfur_font_create` | `<sulfur/text.h>` |

See the [dependency table](build-and-dependencies.md) for the public Bazel targets and SDK package names. Scene and visual memory loads accept a source location for relative references. Preserve the effective source when the caller fetched the bytes. Prefer location loading for a document whose dependencies need normal filesystem or HTTP access. Scene memory loads have stricter filesystem and network defaults than location loads. A registered provider URI works as a memory-load base. Use the documented scene resolver configuration when a specialized memory load needs more control. Embed memory loads take a language identifier and have no source-location parameter.

## Register a resource provider once

Use `sulfur_asset_provider_register(scheme, callback, user)` from `<sulfur/format/asset.h>`. The callback receives the containing source, canonical resource URI, byte limit, caller state and output structures. It returns immutable bytes and may supply an effective URI in the same scheme. Supply the effective URI when the provider redirects to a different base. Sulfur resolves nested dependencies against the effective origin, preserves URL and provider identities, and reuses eligible successful HTTP and provider reads within a composed load. Keep local dependencies within the loader's allowed root. Independent loads can retrieve fresh bytes.

Callbacks may run concurrently. Honor the supplied byte limit and keep returned data and location strings valid through resource release. Set the resource's release callback for allocated bytes. Keep registration state alive until `sulfur_asset_provider_unregister` succeeds. Handle `SULFUR_STATUS_RESOURCE_BUSY` by letting outstanding reads or retained resources finish. The external SDK [consumer test](../../../../tests/integration/distribution/consumer.c) registers one provider and serves both a scene and an image from it. The [scene tests](../../../../tests/unit/format/scene_document_test.c) exercise provider-backed nested references.

Use `sulfur_asset_load` or `sulfur_asset_resolve` for direct bounded byte access. The latter accepts a source, reference and optional HTTP and cancellation settings. Release the result with `sulfur_asset_resource_release`. Routine consumers pass a location straight to the capability loader.

## Play and process audio

Use `//:sulfur_format_audio` or SDK `sulfur-format-audio` to load an owned decoder with automatic codec selection. The available codecs include WAV, MIDI, Vorbis, Opus, FLAC, AAC, MP3 and IAMF, with profile and container limits in the codec implementations. The decoder exposes format information, seek, PCM reads, bounded resource creation and source feeding. Release it with `sulfur_audio_decoder_destroy`. The generic memory loader makes its own copy. The [SDK consumer](../../../../tests/integration/distribution/consumer.c) loads WAV bytes, reads frames into a buffer view and checks the samples.

```c
#include <sulfur/format/audio.h>

sulfur_status read_audio(const char *location, const sulfur_audio_buffer_view *output,
    size_t *frames_read)
{
    sulfur_audio_decoder *decoder = NULL;
    sulfur_status status = sulfur_audio_load(location, &decoder);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_decoder_read(decoder, output, frames_read);
        sulfur_audio_decoder_destroy(decoder);
    }
    return status;
}
```

Supply an output view in a format supported by the decoder. For repeated reads, retain one decoder through the stream. PCM buffers, sources, destinations, mixers and graphs are available through `<sulfur/audio.h>` and `<sulfur/audio/graph.h>` with `//:sulfur_audio` or `sulfur-audio`.

Create an Audio context and call `sulfur_audio_playback_create` or `sulfur_audio_capture_create` with a stream description and `SULFUR_AUDIO_DEFAULT_DEVICE` for the backend's default. The default Linux backend initializes on demand when its PipeWire companion is available. Start the stream, write or read PCM frames, and destroy the stream before its context. If the system backend is unavailable, handle the returned status. For deterministic offline work use Audio renderers directly or deliberately initialize `sulfur_audio_offline_backend()` with `sulfur_audio_backend_initialize` for offline streams. Use the individual codec headers or a custom list to `sulfur_audio_decoder_open` only for specialized codec work.

## Play video

Use `//:sulfur_video_load` or `sulfur-format-video`. The built-in integrated loader handles WebM with AV1 video and optional Opus audio. Use the `_with_options` variants for muted playback, a borrowed audio context, or Event delivery. Keep any supplied context alive until playback is destroyed.

1. Load a location or bytes and call `sulfur_video_playback_play(playback, now_ns)` with a monotonic timestamp.
2. On each tick call `sulfur_video_playback_update(playback, now_ns, NULL, &frame)`. Integrated playback feeds the decoders and manages the audio stream and its clock. A successful update may return no new frame.
3. Present a returned frame and release it with `sulfur_video_frame_release`. With `<sulfur/graphics_video.h>`, update a reusable `sulfur_graphics_video` and draw its borrowed texture. The conversion path copies the converted buffer to the texture on the GPU.
4. Use the existing pause, stop, seek, speed and loop operations. Seek and loop reset the integrated audio and video together. Destroy playback and its presentation objects at teardown.

```c
#include <sulfur/video_playback.h>

sulfur_status start_video(const char *location, uint64_t now_ns, sulfur_video_playback **playback)
{
    sulfur_status status = sulfur_video_load(location, playback);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_video_playback_play(*playback, now_ns);
        if (status != SULFUR_STATUS_SUCCESS) {
            sulfur_video_playback_destroy(*playback);
            *playback = NULL;
        }
    }
    return status;
}
```

The [video player](../../../../examples/video/play.c) is a complete windowed example using the generic loader. The [recording test](../../../../tests/integration/video/recording_test.c) exercises integrated seeking and looping. For a custom producer use `sulfur_video_playback_create_with_source` or the generic frame queue. Pass an external audio clock to update only when using external Audio coordination. Use the AV1, Opus and WebM interfaces directly when manipulating encoded streams, packets or container metadata.

## Record video and audio

Use `<sulfur/format/video/recording.h>` with `//:sulfur_video_recording` or `sulfur-format-video`. Start with `sulfur_video_recording_config_default`, set the video format and the optional Opus audio format, and call `sulfur_video_recording_create(&config, &inputs, path, &recording)`. Pass an existing Audio source or renderer in `inputs` when recording sound. Keep it alive until recording is destroyed.

For a finished, matching-size offscreen target, use `sulfur_graphics_video_capture_source(video, target)`, then `sulfur_video_recording_capture(recording, source, timestamp_ns, duration_ns)` at the intended cadence. The recorder pulls audio for that interval when configured with an Audio source or renderer. Capture converts from the target on the GPU and reads the resulting planes back for the CPU encoder. For an offline producer, submit timestamped frames and PCM directly or use a custom capture callback. Check the result of `sulfur_video_recording_finalize` before destroying the recording. The [recording integration test](../../../../tests/integration/video/recording_test.c) shows both timestamped capture and direct submission.

See [Scene](scene.md), [Graphics](graphics.md), and [Embedding](embedding.md) for complete workflows with their loaders.

## 2. Raster & HDR Images: PNG, JPEG, BMP, PGM/PPM, Radiance RGBE (`<sulfur/format/image.h>`)

- **Target**: `//:sulfur_format_image`
- **Loaders** (auto-detect format by magic bytes):
  - `sulfur_image_load_file(path, &limits, &image)`
  - `sulfur_image_decode_memory_with_limits(data, byte_count, &limits, &image)` / `sulfur_image_decode_memory(...)`
  - `sulfur_image_decode_data_uri_with_limits(uri, &limits, &image)` / `sulfur_image_decode_data_uri(...)` (base64 or percent-encoded `data:`)
- **Inspection & Ownership**:
  - `sulfur_image_get_info(image, &info)` — `width`, `height`, `stride`, `byte_count`, `pixel_format` (`SULFUR_IMAGE_RGBA8` or `SULFUR_IMAGE_RGBA32F`), `alpha_mode` (`SULFUR_IMAGE_ALPHA_STRAIGHT`), `color_encoding` (`SRGB` or `LINEAR`).
  - Borrow pixels via `sulfur_image_get_pixels(image, &rgba8)` or `sulfur_image_get_pixels_rgba32f(image, &rgba32f)`.
  - Use `sulfur_image_get_layout` and `sulfur_image_get_mip_level` for KTX2 arrays, cubemaps, volumes, and compressed blocks. A mip is tightly packed in layer, face, and depth order. The reported stride is the size of one row of texels or blocks.
  - Use `sulfur_image_create` to copy caller-provided pixels into an owned image. For PNG numeric channels, set `sulfur_image_limits.retain_png_samples` during decode and use `sulfur_image_get_data_pixels` for the sample view. Inspect `has_separate_data` when the sample view needs to differ from the color view.
  - CPU alpha hit test: `sulfur_image_alpha_hit_test(image, x, y, threshold, &inside)`.
  - Destroy owned handle with `sulfur_image_destroy(image)`.
- **Default `sulfur_image_limits`** (`0` = default): `64 MiB` source, `16,384` max dimension, `64 Mi` pixels, `256 MiB` decoded, `640 MiB` temporary heap, `512 MiB` JPEG coefficients, `256` JPEG scans.
- **Format Coverage & Unsupported Cases**:
  - **PNG** (`sulfur_image_get_png_info`): All 5 color types & bit depths, Adam7 interlace, all 5 filters, DEFLATE, `tRNS`, `sRGB`, `gAMA`/`cHRM`->sRGB conversion, full-range sRGB `cICP`. APNG decodes static default image. Non-sRGB `cICP` or ICC-only profiles return `SULFUR_STATUS_UNSUPPORTED`. Output: straight-alpha sRGB `RGBA8`.
  - **JPEG** (`sulfur_image_get_jpeg_info`): 8-bit Huffman baseline (`SOF0`) and progressive (`SOF2`) DCT, multi-scan, restart intervals, Grayscale/RGB/YCbCr (bilinear chroma upsampling)/CMYK/YCCK, JFIF/Adobe/EXIF resolution, and automatic application of all 8 EXIF orientations. Arithmetic coding, 12-bit/lossless JPEG, unknown height (`DNL`), and embedded ICC (`APP2`) return `SULFUR_STATUS_UNSUPPORTED`. Output: opaque sRGB `RGBA8`.
  - **WebP**: libwebp decodes static and animated canvases as straight-alpha RGBA8. Little CMS maps embedded RGB ICC profiles to sRGB. The ordinary pixel view exposes the first canvas. Use `sulfur_image_get_animation_info`, `sulfur_image_get_animation_frame`, and `sulfur_image_animation_frame_at` for frame timing, borrowed canvases, and elapsed-time lookup. The decoded-byte limit covers all frame pixels.
  - **BMP**: Uncompressed 24-bit BGR and 32-bit BGRA (`RGBA8`). RLE/indexed/bitfield BMPs are unsupported.
  - **PGM / PPM**: Binary `P5` (grayscale) and `P6` (RGB) with maxval `255` (`RGBA8`). ASCII `P2`/`P3` and 16-bit maxvals are unsupported.
  - **Radiance HDR (`.hdr` / RGBE)**: Decodes into linear `SULFUR_IMAGE_RGBA32F` (`sulfur_image_get_pixels_rgba32f`); exposure headers do not scale decoded values.
  - **KTX2**: Supports Zstandard and ZLIB supercompression, authored mips, cubemaps, arrays, and 3D volumes. Formats applies orientation and swizzle to decoded RGBA8 and exposes remaining metadata for native compressed blocks. See the README for supported block formats.
  - **Basis Universal in KTX2**: Zstandard-supercompressed UASTC LDR and BasisLZ ETC1S decode to RGBA8. The loader can also retain ASTC 4×4, BC7, or ETC2 mip variants for UASTC and ETC2 or BC7 variants for ETC1S. The variants share the decoded-image budget and carry the source layer and face layout.
- **Rendering Integration**: `sulfur_graphics_texture_create_from_image`, `sulfur_graphics_texture_update_from_image`, `sulfur_graphics_sprite_geometry_create_from_image`, `sulfur_graphics_environment_create` (`source.image`), `sulfur_window_set_title_icon`.

## 3. Scalable Vector Graphics: SVG (`<sulfur/format/svg.h>`, `<sulfur/graphics_svg.h>`)

- **Targets**: `//:sulfur_format_svg` (CPU parse/DOM/bounds/geometric hit test, Expat 2.10.0) and `//:sulfur_graphics_svg` (Vulkan rendering/textures/alpha hit test/ink bounds).
- **Loaders & Inspection**: `sulfur_svg_load_{file,file_config,memory,memory_config,string}`, `sulfur_svg_get_info`, `sulfur_svg_has_element`, `sulfur_svg_find_element`, `sulfur_svg_root`/`node_children`/`node_next`/`node_name`/`node_attribute`/`node_text`, `sulfur_svg_set_stylesheet` (increments `sulfur_svg_revision`), `sulfur_svg_get_bounds`, `sulfur_svg_hit_test`, `sulfur_svg_last_diagnostic`, `sulfur_svg_destroy`.
- **Supported Subset**: Shapes, paths (cubic/quadratic Béziers, arcs), nonzero/even-odd fills, strokes/dashes/caps/joins, nested viewports/transforms, `<use>`/IDs, CSS selectors & custom properties, linear/radial gradients, clip paths/unions, alpha/luminance masks, `<pattern>`, group opacity, embedded data-URI raster/SVG `<image>` (up to 8 nested SVGs), UTF-8 `<text>`/`<tspan>`, and 13 filter primitives (Gaussian blur `<= 128 px`, offset, flood, color matrix, component transfer, blend, composite, merge, drop shadow, morphology, convolve matrix, displacement map, lighting).
- **Explicitly Unsupported**: DTDs/external XML entities (rejected), external file/network `<image>` URLs, `paint-order`, `mix-blend-mode`, CSS `transform-origin`, `feTurbulence`, `feImage`, `feTile`, `BackgroundImage`, `kernelUnitLength`, CSS `font-family` selection, `<textPath>`, glyph position lists, complex text shaping/wrapping.
- **Rendering Integration**: `sulfur_graphics_draw_svg`, `sulfur_graphics_draw_svg_with_font`, `sulfur_graphics_texture_create_from_svg[_options]`, `sulfur_graphics_texture_update_from_svg`, `sulfur_graphics_svg_rasterize[_natural]`, `sulfur_graphics_svg_hit_test`, `sulfur_graphics_svg_get_ink_bounds`, `sulfur_graphics_sprite_geometry_create_from_svg`, and UI control SVG skins.

## 4. Wavefront OBJ and MTL (`<sulfur/format/obj.h>`)

- **Targets**: `//:sulfur_format_obj` (CPU) or `//:sulfur_graphics_obj` (CPU + `//:sulfur_graphics_mesh`).
- **Loaders**: `sulfur_obj_config_default`, `sulfur_obj_load_{file,memory,string}`, standalone `sulfur_mtl_load_{file,memory}`. Inspect via `sulfur_obj_get_mesh(obj)` (borrowed `const sulfur_mesh_asset *`), `sulfur_obj_get_material_libraries`, `sulfur_obj_diagnostic { file, line, reason }`, `sulfur_obj_profile`, and free with `sulfur_obj_destroy`.
- **Supported**: `v` (XYZ, XYZW, XYZRGB), `vt`, `vn`, `f` (1-based & negative indices, planar concave triangulation), `l`, `p`, `o`, `g`, `s` (smoothing groups), `mtllib`, `usemtl`; MTL `newmtl`, `Ka`, `Kd`, `Ks`, `Ke`, `Ns`, `d`/`Tr`, `illum`, PBR `Pr`/`Pm`, `map_Ka`, `map_Kd`, `map_Ks`, `map_Ns`, `map_Ke`, `map_d`, `bump`/`map_Bump`, `norm`, `map_Pr`, `map_Pm`, `refl` (`sphere` & `cube_*`), `disp` (metadata only), options `-s`, `-o`, `-clamp`, `-imfchan`, `-bm`, `-mm`, `-blendu`, `-blendv`, `-texres`, `-type`.
- **Unsupported**: Nonplanar faces, 7-value `v` lines, NURBS/free-form curves/surfaces, `call`/`csh`, clearcoat/sheen/anisotropy, XYZ/spectral colors, procedural textures, GPU displacement rendering.

## 5. Autodesk FBX (`<sulfur/format/fbx.h>`)

- **Target**: `//:sulfur_format_fbx` (pinned `ufbx` v0.23.1).
- **Loaders**: `sulfur_fbx_config_default(&cfg)`, `sulfur_fbx_load_{file,memory}(..., &diag, &fbx)`, `const sulfur_scene_asset *scene = sulfur_fbx_get_scene(fbx)` (borrowed until `sulfur_fbx_destroy(fbx)`).
- **Capabilities**: Binary & ASCII FBX; selective loading booleans (`load_{geometry,materials,textures,skeletons,animation,cameras,lights,morphs}`); optional `target_axes` and `target_unit_meters` conversion; parent-first hierarchy with pivot/helper-node baking; multi-material meshes & instances; embedded and root-bounded external textures; linear/rigid skeletal skinning (top `max_influences` renormalized); morph shapes; baked transform/morph animation clips (`bake_rate`); perspective/orthographic cameras; point/directional/spot lights.
- **Diagnostics**: `sulfur_fbx_diagnostic { file, reason, kind, warning_count }` (`PARSER`, `UNSUPPORTED`, `RESOURCE`, `GEOMETRY`, `SKELETON`, `ANIMATION`, `LIMIT`).
- **Unsupported**: Dual-quaternion/additive skinning, vertex caches, NURBS/procedural geometry, FBX area-light dimensions without reliable emitter geometry, layered/procedural shader graphs.
- **Rendering Integration**: Instantiate with `sulfur_scene_instance_create(scene, &inst)`, evaluate with `sulfur_animation_*` + `sulfur_scene_instance_update`, and render via `sulfur_graphics_scene_renderer` (`//:sulfur_graphics_scene`, see `examples/graphics/fbx.c`).

## 6. Format-Independent Model Loader (`<sulfur/format/model.h>`)

- **Target**: `//:sulfur_format_model`
- Use `sulfur_model_load` for locations or `sulfur_model_load_memory` for bytes when working directly with the model representation. Borrow its Scene asset with `sulfur_model_get_scene` and release the owner with `sulfur_model_destroy`.
- `SULFUR_MODEL_AUTO` recognizes OBJ, FBX, glTF JSON and GLB. The generic scene document operation exposes the common runtime and diagnostics on top of model conversion.

## 7. Extensible 3D: X3D (`<sulfur/format/x3d.h>`, `<sulfur/format/x3d_static_scene.h>`)

Use the [generic scene document loader](scene.md) for X3D scenes, including mixed-format Inline. The specialized X3D converter exposes `resolve_relative` for adapter work that supplies its own contextual resource policy. Preserve the effective URL of each containing document. The native gallery uses the existing bounded Networking and Asset APIs and keeps fetched assets in memory for the active load. Use original external URLs on selection and keep third-party scene files out of Git, build inputs and distributions.

X3D XML uses two headless targets and rejects DTDs and external XML entities.

1. **X3D Document & Field Parser (`<sulfur/format/x3d.h>`, `//:sulfur_format_x3d`)**:
   - Start with `sulfur_x3d_config_default` and `sulfur_x3d_document_load_memory` or `sulfur_x3d_document_load_file`. Inspect metadata, nodes, DEF names, typed SF/MF fields and Script interfaces with `sulfur_x3d_get_info`, `sulfur_x3d_get_node`, `sulfur_x3d_find_def`, `sulfur_x3d_get_metadata`, `sulfur_x3d_find_field` and `sulfur_x3d_get_script_fields`.
   - `sulfur_x3d_resolve_resource_at` returns resource data and location. Standalone values parsed with `sulfur_x3d_field_parse` use `sulfur_x3d_field_destroy`. Destroy the owning parsed document with `sulfur_x3d_document_destroy`.
2. **Scene Conversion and Runtime (`<sulfur/format/x3d_static_scene.h>`, `//:sulfur_format_x3d_static_scene`)**:
   - Use `sulfur_x3d_document_convert` for configured composition, or the convenience `sulfur_x3d_load_memory` and `sulfur_x3d_load_file` entry points. `sulfur_x3d_get_scene` returns a borrowed `const sulfur_scene_asset *` for Scene instances and the format-independent renderer. Keep the model alive until dependent runtimes, renderers and instances are destroyed.
   - The converter handles shared definitions, indexed and generated geometry, spatial Text, textures and materials, bindable camera and atmosphere state, and supported runtime hierarchy edits. Consult the README support matrix for exact node and field coverage. The supported encoding is X3D XML.
   - Inspect composition diagnostics in the result of `sulfur_x3d_get_scene_info` and runtime diagnostics with `sulfur_x3d_runtime_diagnostics`. In the current checkout, `sulfur_x3d_document_diagnostic.recovered` marks a failed Script candidate superseded by a fallback. Preserve recovered diagnostics for inspection.
   - Use `sulfur_x3d_runtime_enable_scripts_with_permission` to check the defining document and each external script candidate before compilation. The callback sees effective origins, including redirects and reused Inline documents. Approved scripts still run under the worker policy.

Use `sulfur_x3d_runtime_create` and `sulfur_x3d_runtime_step` to dispatch
typed ROUTEs through Sulfur Event. Inspect authored routes with
`sulfur_x3d_get_route` and live routes and IMPORT/EXPORT declarations with
`sulfur_x3d_runtime_route` and `sulfur_x3d_runtime_get_name`. Imported aliases
refer to the original exported node in its specific Inline instance. Keep
the Scope ID alongside a source node ID for runtime commands.

Use the runtime's pointer, key, cancellation and collision entry points to
publish sensor input from the application's viewport and input events.
Drain pending loads with `sulfur_x3d_runtime_take_inline`, load the job off the
runtime thread with `sulfur_x3d_inline_job_load`, and publish it back with
`sulfur_x3d_runtime_complete_inline`. The same job API handles Script source
replacement. Check `sulfur_x3d_inline_job_is_script` when the host needs to
distinguish job types.

Use the existing local prototype pipeline for both `ProtoDeclare` and
`ExternProtoDeclare`. Prototype interface defaults and overrides are applied
during Scene conversion. `IS/connect` uses typed Event connections when the
underlying field has runtime support. An external prototype resolves in the
same cancellable composition as Inline. Resolve a library's relative assets
from its effective URL and keep parsed libraries specific to the active load.
Use in-memory deterministic resolver callbacks in tests. Never persist or
bundle downloaded gallery assets.

Pass Script output through the existing typed ROUTE endpoints. Keep untrusted
ECMAScript inside the dedicated QuickJS worker. Enable source resolution with
`sulfur_x3d_config.enable_scripts` and attach the worker with
`sulfur_x3d_runtime_enable_scripts`. Resolve external source from
the defining document using the same authorized resolver and composition
limits as Inline. Grant direct Scene access only through scope-checked broker
handles. X3D 4.0 `Script.load` controls activation and can be routed.
`Browser.version` and `Browser.getVersion()` report
`sulfur_version_string`. The README lists supported Script and SAI operations.

### X3D HAnim

HAnim converts to existing Scene definitions and Animation resources.
Humanoid joint, segment, and site lists reference authored skeletal nodes.
Skin weights and displacer offsets use mesh builder attribute origins.
Keep binding geometry immutable and apply typed runtime edits to the Scene
instance. HAnimMotion uses the shared runtime clock. Schedule redraws using
`sulfur_x3d_runtime_motion_deadline` and inspect playback with
`sulfur_x3d_runtime_get_motion`. Refer to the README support matrix for
coverage by component level.

## 8. HTTP and HTTPS (`<sulfur/network.h>`)

Use `//:sulfur_network` on Linux. Set timeout, body-size and redirect limits
with `sulfur_http_config_default` and its configuration struct. Use
`sulfur_http_resolve_url` for relative references and `sulfur_http_get` to start
a GET on the request's worker. An optional host allowlist applies across
redirects.

`sulfur_http_poll` returns `SULFUR_STATUS_RESOURCE_BUSY` until completion and
delivers the response once. Check the transport result and HTTP status
separately. Release the response's body, content type and effective URL with
`sulfur_http_response_destroy`. Use `sulfur_http_cancel` to request
cancellation and `sulfur_http_request_destroy` to join and release the worker.
Keep polling and destruction on the caller's owner thread. See
`examples/graphics/x3d_remote.c` and `tests/unit/http_test.c`.

## 9. glTF 2.0 and GLB (`<sulfur/format/gltf.h>`)

Use `//:sulfur_format_gltf` for headless JSON and GLB loading, object and
extension inspection, and typed accessor reads. File loads resolve external
buffers under the source directory or configured asset root. Memory loads
require an application resolver for external buffers.

Use `sulfur_gltf_accessor_read_f32` for normalized components,
`sulfur_gltf_accessor_read_u32` for exact unsigned components, and
`sulfur_gltf_accessor_read_raw` for raw values. Ranges include interleaved,
matrix-padded and sparse data. The document owns its input copy and any
resources transferred by the resolver. Keep borrowed data and location
strings valid through `sulfur_gltf_document_destroy`.

Required unsupported extensions are reported by
`sulfur_gltf_document_validate`. Phase 1 supports inspection and core buffer
reads. See `website/guides/gltf-phase1-api.md` for API and distribution boundaries.
