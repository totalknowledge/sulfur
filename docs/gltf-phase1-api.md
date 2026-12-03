# glTF and GLB Phase 1 API inventory

The native glTF adapter is available through `//:sulfur_format_gltf`.
Its only Sulfur dependency is `//:sulfur_format_asset`. The same document
and accessor APIs handle glTF JSON and GLB. The common model target uses
the adapter for format detection and dispatch.

## Public interfaces

All rows below are part of the Linux Format distribution. The public
headers are under `include/sulfur/format/` and staged in `dist/include/`.

| Interface | Owner and implementation | Consumers and compatibility | Verification |
| --- | --- | --- | --- |
| `sulfur_asset_resource`, `sulfur_asset_location`, `sulfur_asset_resolve_fn`, `sulfur_asset_resolve_relative_fn` | Asset, `asset.h` | Existing contracts reused by OBJ, FBX, X3D and glTF. Layouts and callback signatures are unchanged. | `gltf_test`, `obj_test`, `fbx_test`, `x3d_test` |
| `sulfur_asset_limits`, `sulfur_asset_failure`, `sulfur_asset_diagnostic` | Asset, `asset.h` | Additive general resource policy and diagnostic types used by the glTF loader. | `gltf_test` |
| `sulfur_asset_data_uri_decode`, `sulfur_asset_resource_release` | Asset, `asset/data_uri.c` and `asset/resource.c` | Additive binary decode and ownership APIs. Size is explicit and the result can contain zero bytes. | `gltf_test`, `image_test`, `svg_graphics_test` |
| `sulfur_gltf_document`, `sulfur_gltf_config`, `sulfur_gltf_format`, `sulfur_gltf_diagnostic`, `sulfur_gltf_diagnostic_kind`, `SULFUR_GLTF_NO_INDEX` | glTF, `gltf.h` | Additive types for document ownership, selection, limits and failure context. | `gltf_test`, both distribution tests |
| `sulfur_gltf_config_default`, `sulfur_gltf_document_load_file`, `sulfur_gltf_document_load_memory`, `sulfur_gltf_document_destroy` | glTF, `gltf/gltf.c` | Additive synchronous loading and destruction. File loads transfer the source buffer directly into the handle. Memory loads make one source copy. | `gltf_test`, both distribution tests |
| `sulfur_gltf_info`, `sulfur_gltf_object_kind`, `sulfur_gltf_object_info`, `sulfur_gltf_primitive_info` | glTF, `gltf.h` | Additive metadata and object table descriptors. | `gltf_test`, both distribution tests |
| `sulfur_gltf_document_validate`, `sulfur_gltf_get_diagnostic`, `sulfur_gltf_get_info`, `sulfur_gltf_get_json`, `sulfur_gltf_get_extension`, `sulfur_gltf_get_object`, `sulfur_gltf_get_primitive`, `sulfur_gltf_get_attribute` | glTF, `gltf/inspect.c` | Additive inspection APIs. The sized JSON covers properties beyond the typed surface. | `gltf_test`, both distribution tests |
| `sulfur_gltf_buffer_info`, `sulfur_gltf_buffer_view_info`, `sulfur_gltf_accessor_info`, `sulfur_gltf_buffer_target`, `sulfur_gltf_component_type`, `sulfur_gltf_element_type` | glTF, `gltf.h` | Additive binary layout descriptors. | `gltf_test`, both distribution tests |
| `sulfur_gltf_get_buffer`, `sulfur_gltf_get_buffer_view`, `sulfur_gltf_get_accessor`, `sulfur_gltf_accessor_read_f32`, `sulfur_gltf_accessor_read_u32`, `sulfur_gltf_accessor_read_raw` | glTF, `gltf/inspect.c` and `gltf/accessor.c` | Additive borrowed buffer views and checked caller-owned output. Raw doubles retain every core component exactly. | `gltf_test`, both distribution tests |
| `sulfur_model_format`, `SULFUR_MODEL_GLTF`, `SULFUR_MODEL_GLB`, `sulfur_model_config`, `sulfur_model_diagnostic`, `sulfur_model_load_file`, `sulfur_model_load_memory` | Model, `model.h` and `model.c` | Existing enum values and function signatures are preserved. The two structs grow to carry glTF configuration and diagnostics. **Existing binaries that pass either struct must recompile.** Existing aggregate initialization remains source-compatible. Successful loading still returns a usable Scene asset. | `fbx_test`, `gltf_test` |

Resolver results may transfer ownership through the existing release
callback. Borrowed data and locations must remain valid and immutable for
the document's lifetime. With no release callback, the loader does not
free the caller's storage. Each accepted external URI is charged once for
the actual bytes returned. Repeated references borrow that retained copy.
A cancellation can be observed after the resolver returns even when the
callback itself blocks.

`sulfur_gltf_document_validate` reports unsupported required extensions.
The Phase 1 extension implementation inventory is empty. Undecoded
extension data remains inspectable where its core representation is safe.
The adapter inspects core accessors and retains parsed object data for
future phases. Image decoding from glTF, extension decoding, Scene
conversion, animation playback and rendering are deferred. Validation
covers container, resource, core binary layout and selected object-schema
rules. It does not replace the full Khronos conformance validator.

## Internal and file-private interfaces

| Identifier or group | Classification and ownership | Previous location, consumers and contract |
| --- | --- | --- |
| `asset_normalize_path`, `open_asset`, `asset_read_file`, `asset_release_buffer` | Internal Asset, `asset/filesystem.c` | Extracted from inline `asset_io_internal.h` into one implementation. OBJ, FBX, X3D and glTF reuse the bounded filesystem paths. |
| `asset_relative_path`, `asset_parent_directory`, `asset_file_resource` | Internal Asset, `asset/filesystem.c` | New common path derivation, root comparison and owned-read result. Replaces repeated root/prefix logic in OBJ, FBX and glTF. `fbx_read` retains its format-facing boundary and delegates. |
| `asset_read_le`, `asset_hex_digit` | Internal Asset, `asset_io_internal.h` and `asset/data_uri.c` | Replaces Image's local `read_le16` and `read_le32` and repeated hexadecimal decoding. Image and glTF consume the shared utilities. |
| `asset_data_uri_decode`, `asset_data_uri_decode_until`, `sulfur_data_uri_decode` | Internal Asset, `asset/data_uri.c` | Extracted from Image. `sulfur_data_uri_decode` keeps the legacy signature and default limit for SVG Graphics. Image uses the allocation-aware path. glTF uses the deadline-aware path. |
| `b64_val`, `escaped_octet`, `read_until`, `valid_location` | File-private Asset | `b64_val` moved from Image. Percent octets, bounded reads and callback location checks are private to the owning implementation. |
| `asset_image_info` | Internal Image, `image/image.c` | Moved from `asset_io_internal.h`; OBJ, FBX and X3D continue to use Image for RGBA transparency inspection. |
| `asset_resolve`, `asset_diagnostic` | Internal Asset, `asset/resource.c` | New shared validation and rollback. Replaces duplicated callback dispatch and invalid-resource cleanup in `x3d_document_resolve_reference`, `resolve_runtime_inline`, OBJ `resolve` and `fbx_texture_image`. Format code retains its original field, line and texture context. |
| `asset_deadline`, `asset_deadline_start`, `asset_deadline_check`, `asset_budget`, `asset_charge` | Internal Asset, `asset_io_internal.h` and `asset/resource.c` | Monotonic deadline and cooperative cancellation extracted from X3D `composition_status`. Reused by X3D and glTF. OBJ shares bounded counter updates. X3D keeps its prototype, Inline and synchronized runtime counters. |
| `gltf_identify_json` | Internal Format, `gltf/dispatch.h` and `gltf/gltf.c` | Validated JSON identification for format dispatch. The model adapter never includes a cgltf header. |
| `gltf_failure`, `gltf_checkpoint`, `gltf_load_buffers`, `gltf_validate_structure`, `gltf_validate_layout`, `gltf_validate_values`, `gltf_component`, `gltf_inspect`, `gltf_json_valid`, `gltf_buffer` | Internal glTF, `gltf/gltf_internal.h` | New cross-file adapter interfaces. Ownership stays private to Format. |
| `container`, `parser_allocate`, `parser_free`, `parse_json`, `layout_for`, `range_fits`, `read_values`, `external_buffer`, `embedded_buffer`, `validate_graph` | File-private glTF | Container scanning, parser allocation, typed layout, and safe loading and validation. No public representation depends on cgltf. |
| `cgltf_parse`, `cgltf_validate`, `cgltf_free`, `cgltf_component_size`, `cgltf_num_components` | Private third-party dependency | Reused, pinned at [cgltf v1.15](https://github.com/jkuhlmann/cgltf/tree/v1.15). The local patch validates integer syntax and target values, handles JSON escapes and final matrix padding, and allows bounded Sulfur hierarchy validation. Sulfur supplies buffer storage and uses cgltf validation before assigning binary data. |
| `sulfur_http_resolve_url` | Public Networking, `network.h` and `src/network/http.c` | Unchanged. Host HTTP resolvers can reuse it under their redirect and host policies. Format and Asset have no Networking dependency. |

The adapted image, OBJ, FBX, and X3D paths have dedicated regression
tests. Public signatures for those formats are unchanged by this phase.
The legacy SVG binary-URI helper is an internal interface and retains its
calling convention.

## Source sizes

The before column uses the workspace's staged baseline, including the
X3D changes already present when Phase 1 started.

| Existing source | Before | After |
| --- | ---: | ---: |
| `src/format/asset_io_internal.h` | 156 | 75 |
| `src/format/image/image.c` | 1,574 | 1,408 |
| `src/format/image/image_internal.h` | 35 | 33 |
| `src/format/obj/obj.c` | 1,852 | 1,850 |
| `src/format/fbx/fbx.c` | 550 | 539 |
| `src/format/fbx/material.c` | 254 | 253 |
| `src/format/x3d/document.c` | 2,181 | 2,172 |
| `src/format/x3d/x3d.c` | 14,902 | 14,895 |
| `src/format/svg/graphics_svg.c` | 3,420 | 3,421 |
| `src/format/model.c` | 138 | 228 |

| New source or header | Lines |
| --- | ---: |
| `src/format/asset/data_uri.c` | 232 |
| `src/format/asset/filesystem.c` | 196 |
| `src/format/asset/resource.c` | 142 |
| `include/sulfur/format/gltf.h` | 179 |
| `src/format/gltf/accessor.c` | 431 |
| `src/format/gltf/buffer.c` | 294 |
| `src/format/gltf/dispatch.h` | 9 |
| `src/format/gltf/gltf.c` | 392 |
| `src/format/gltf/gltf_internal.h` | 41 |
| `src/format/gltf/inspect.c` | 194 |
| `src/format/gltf/json.c` | 200 |
| `src/format/gltf/validation.c` | 130 |
| `tests/unit/format/gltf_test.c` | 429 |
| `tests/integration/format/gltf_distribution_test.c` | 78 |

## Build and distribution

`//:sulfur-format` and `//:libsulfur_format_shared` build the Format archive
and shared object. `//:sulfur-scene` and `//:libsulfur_scene_shared` package
the native Scene and Mesh implementation. The Format library links against
Scene for mesh construction. The packaged `sulfur-format` pkg-config entry
includes that dependency. Use `sulfur-scene` for native mesh construction.

### Building geometry from a glTF or GLB document

`sulfur_gltf_build_mesh` converts one authored mesh into an owned `sulfur_mesh`.
The mesh can outlive its document and uses the standard `sulfur_mesh_view`,
`sulfur_mesh_get_mappings`, and `sulfur_mesh_destroy` APIs. Each authored
primitive has a section. Its index is the section identity and source batch.
Attribute origins identify accessor elements within a primitive.

All seven primitive modes support indexed and sequential vertices. The
converter reads `POSITION`, `NORMAL`, `TANGENT`, `TEXCOORD_0`, and `COLOR_0`
using the document's accessor decoding, including normalization, stride, and
sparse overrides. RGB colors receive an alpha of one. Triangles with missing
normals receive flat normals, and tangents authored without normals stay in
the source document. Repeated indices remain represented in the expanded
topology and its source mappings.

The mesh conversion uses the default material for each section. Source
materials, additional attribute sets, skinning inputs, and morph targets remain
accessible through document inspection. Full glTF scene creation through
`sulfur_model_load_*` is outside this mesh API. Required unsupported extensions
are reported through the existing document validation. Optional mesh limits
can further constrain both temporary and retained conversion allocations.


To build and verify the Linux SDK, run `./scripts/distribute`. Use
`--subsystem format` to stage Format and its dependencies. The SDK includes
the complete public header tree and the cgltf license. See the
[distribution instructions](../README.md#linux-sdk-distribution) for
external application linking and verification.
