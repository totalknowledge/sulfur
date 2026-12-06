# glTF and GLB API inventory

This guide records a glTF implementation phase. See the [current generic Scene API workflow](technical-reference.md#format-independent-scene-documents) for application loading and SDK dependencies.

The native glTF adapter is available through `//:sulfur_format_gltf`.
The same adapter parses glTF JSON and GLB and uses the shared Mesh and Scene
targets to build static models. Both common model loaders publish a native
Scene asset for glTF and GLB.

## Public interfaces

The SDK stages the public headers under `dist/include/sulfur/`.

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
| `sulfur_model_format`, `SULFUR_MODEL_GLTF`, `SULFUR_MODEL_GLB`, `sulfur_model_config`, `sulfur_model_diagnostic`, `sulfur_model_load_file`, `sulfur_model_load_memory` | Model, `model.h` and `model.c` | Existing enum values and function signatures are preserved. The two structs grow to carry glTF configuration, scene selection, and diagnostics. **Existing binaries that pass either struct must recompile.** Existing aggregate initialization remains source-compatible. Successful loading still returns a usable Scene asset. | `fbx_test`, `gltf_test` |
| `sulfur_gltf_build_mesh`, `sulfur_gltf_build_scene`, `sulfur_gltf_build_scene_with_sources` | Format | Build owned Mesh and Scene resources. Scene conversion can select an authored scene explicitly. | See Bazel and SDK consumer tests. |
| `sulfur_gltf_node_links`, `sulfur_gltf_get_node_links`, `sulfur_gltf_animation_path`, `sulfur_gltf_animation_channel`, `sulfur_gltf_get_animation_channel`, `sulfur_gltf_get_morph_attribute` | Format | Typed source-indexed inspection for future animation, camera and skin conversion. | See Bazel and SDK consumer tests. |
| `sulfur_model_get_scene`, `sulfur_model_get_gltf_sources`, `sulfur_model_destroy` | Format | Common loader owns native Scenes for OBJ and glTF/GLB. FBX imported assets retain their borrowed lifetime contract. | See Bazel and SDK consumer tests. |
| `sulfur_mesh_section_source`, `sulfur_mesh_attribute_kind`, `sulfur_mesh_attribute_set`, `sulfur_mesh_input_attribute_set`, `sulfur_mesh_asset_get_attribute_set` | Scene, Mesh | Extra sets are ordered by kind and number. Existing arrays provide set zero. A source index refers to the value in the source batch. | See Bazel and SDK consumer tests. |
| `sulfur_mesh_generate_tangents`, `sulfur_mesh_compact_polygon_runs` | Scene, Mesh | Select UVs by section, return new-to-old vertex indices, and preserve source polygon and corner indices. | See Bazel and SDK consumer tests. |
| `sulfur_mesh_copy`, `sulfur_mesh_generate_normals`, `sulfur_mesh_recalculate_bounds`, `sulfur_mesh_asset_validate`, `sulfur_mesh_remove_unreferenced`, `sulfur_mesh_remap_vertices`, `sulfur_mesh_deduplicate`, `sulfur_mesh_combine_sections`, `sulfur_mesh_reverse_winding`, `sulfur_mesh_transform`, `sulfur_mesh_rebase_f64_to_f32` | Scene, Mesh | Shared implementations preserve additional attributes and provenance. Section merging compares source identity. | See Bazel and SDK consumer tests. |
| `sulfur_surface_tangent_desc`, `sulfur_surface_tangents_generate`, `sulfur_geometry_planar_texcoords_f32`, `sulfur_transform_decompose_trs_f32` | Math | Surface tangents, planar projection, and signed TRS decomposition. | See Bazel and SDK consumer tests. |
| `sulfur_scene_set_axes`, `sulfur_scene_set_definition_children`, `sulfur_scene_own_resource` | Scene | Axes and units, batched child edges, and ownership by retained Scenes. | See Bazel and SDK consumer tests. |
| `sulfur_sandbox_create_with_runtime` | Embed | Pass a trusted external library path to a single worker at launch. | See Bazel and SDK consumer tests. |

The additions grow `sulfur_mesh_asset`, `sulfur_mesh_section`,
`sulfur_mesh_batch`, `sulfur_mesh_build_options`, `sulfur_mesh_attribute_lengths`, `sulfur_mesh_quality`,
`sulfur_scene_mesh`, and `sulfur_model_config`. This changes their native ABI and
the ABI of any struct embedding them by value. Rebuild consumers and SDK
libraries together. Existing function signatures and opaque handles are
preserved.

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
The adapter covers container, resource, binary layout, hierarchy and selected
object-schema validation. Static conversion publishes renderable geometry.
Material and texture conversion, camera and light creation, skinning, morph
evaluation, and animation playback remain later phases.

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

| Interface or implementation | Owner | Changes |
| --- | --- | --- |
| Allocation, metadata, mesh index and section copies | Mesh, `storage.c` | Moved allocation and destruction from the builder. |
| `temp_acquire`, `mesh_work`, `grow_array`, `valid_build_options`, `builder_section` | Mesh, `builder.c` | Shared construction accounting and integrated source section and stream registration. |
| `validate_attribute`, `read_attribute`, `read_corner`, `size_topology`, `add_primitive`, `emit_batch` | Mesh, `topology.c` | Moved existing topology and attribute sampling. |
| `add_vertex`, `fill_table`, `vertex_hash`, `dedup_equal`, `mesh_builder_free_vertices` | Mesh, `deduplication.c` | Moved hashing and welding. Extra attributes participate in vertex equality. |
| `mesh_builder_register_sets`, `mesh_builder_store_sets`, `mesh_copy_sets`, `mesh_validate_sets`, `mesh_set_data_size`, `mesh_free_sets`, `mesh_attribute_compare` | Mesh, `attributes.c` | Named streams, source mappings, and memory accounting. |
| `remapped_data`, `take_vertex_data`, `apply_vertex_map`, `generate_mesh_normals`, `compare_packed_position` | Mesh, `editing.c`, `normals.c`, `rebase.c` | Moved shared editing, normals, and rebasing. |
| `primitive_batch`, `generate_tangents`, `gltf_node_transform`, `add_mesh`, `release_mesh`, `validate_graph` | Format, `gltf` | Decode all supported sets, convert the selected hierarchy, and own each converted mesh once. |
| `obj_scene`, `release_obj`, `fbx_convert_mesh` | Format | OBJ uses native scene publication. FBX keeps its existing hierarchy and deformation paths and retains named UV sets and source value indices. |
| `default_polygon_texcoords`, `recover_polygon_faces`, `additional_texcoords` | Format, X3D | Delegates projection to Math and compaction to Mesh. Retains X3D policy and diagnoses unsupported coordinate generators. |
| `sulfur_scene_instance_replace_mesh_geometry`, `graphics_geometry_create` | Scene and Graphics | Carries additional streams on replacement and supplies a GPU normal placeholder for mixed unlit topology. |
| `discover_python_home`, `python_platlibdir`, `java_runtime_image`, `launch_worker`, `external_runtime` | Embed and SDK tooling | Resolves external runtimes and records ABI metadata. Removes SDK runtime staging groups and `relocate_python_runtime`. |

The adapted image, OBJ, FBX, and X3D paths have dedicated regression
tests. Public signatures for those formats are unchanged by this phase.
The legacy SVG binary-URI helper is an internal interface and retains its
calling convention.

## Source sizes

The first two tables record the Phase 1 baseline. Current Scene and Mesh
source sizes follow.

| Existing source | Before | After |
| --- | ---: | ---: |
| `src/format/asset_io_internal.h` | 75 | 75 |
| `src/format/image/image.c` | 1,574 | 1,408 |
| `src/format/image/image_internal.h` | 33 | 33 |
| `src/format/obj/obj.c` | 1,852 | 1,850 |
| `src/format/fbx/fbx.c` | 543 | 539 |
| `src/format/fbx/material.c` | 253 | 253 |
| `src/format/x3d/document.c` | 2,181 | 2,172 |
| `src/format/x3d/x3d.c` | 14,902 | 14,895 |
| `src/format/svg/graphics_svg.c` | 3,420 | 3,421 |
| `src/format/model.c` | 281 | 228 |

| New source or header | Lines |
| --- | ---: |
| `src/format/asset/data_uri.c` | 232 |
| `src/format/asset/filesystem.c` | 196 |
| `src/format/asset/resource.c` | 142 |
| `include/sulfur/format/gltf.h` | 179 |
| `src/format/gltf/accessor.c` | 431 |
| `src/format/gltf/buffer.c` | 294 |
| `src/format/gltf/dispatch.h` | 9 |
| `src/format/gltf/gltf.c` | 394 |
| `src/format/gltf/gltf_internal.h` | 41 |
| `src/format/gltf/inspect.c` | 257 |
| `src/format/gltf/json.c` | 200 |
| `src/format/gltf/validation.c` | 130 |
| `tests/unit/format/gltf_test.c` | 429 |
| `tests/integration/format/gltf_distribution_test.c` | 78 |

### Scene and mesh work package

| Source | Physical lines |
| --- | ---: |
| `src/format/gltf/scene.c` | 365 |
| `src/format/gltf/mesh.c` | 371 |
| `src/format/gltf/validation.c` | 162 |
| `src/format/model.c` | 281 |
| `tests/unit/format/gltf_test.c` | 678 |
| `tests/integration/format/gltf_distribution_test.c` | 178 |
| `src/math/geometry/mesh.c` | 834 |
| `src/math/geometry/normals.c` | 309 |
| `src/math/geometry/tangents.c` | 236 |
| `src/mesh/attributes.c` | 308 |
| `src/mesh/builder.c` | 382 |
| `src/mesh/deduplication.c` | 368 |
| `src/mesh/editing.c` | 361 |
| `src/mesh/mesh_internal.h` | 261 |
| `src/mesh/normals.c` | 221 |
| `src/mesh/rebase.c` | 116 |
| `src/mesh/storage.c` | 405 |
| `src/mesh/tangents.c` | 201 |
| `src/mesh/topology.c` | 461 |
| `src/mesh/validation.c` | 437 |

## Build and distribution

`//:sulfur-format-model` and `//:libsulfur_format_model_shared` build the
model format archive and shared object. The `sulfur-format-model` pkg-config
package brings in Scene for mesh construction and the image decoders for
textures. Use `sulfur-scene` for native mesh construction.

### Building geometry from a glTF or GLB document

`sulfur_gltf_build_mesh` converts one authored mesh into an owned `sulfur_mesh`.
The mesh can outlive its document and uses the standard `sulfur_mesh_view`,
`sulfur_mesh_get_mappings`, and `sulfur_mesh_destroy` APIs. Each authored
primitive has a section. Its index is the section identity and source batch.
Attribute origins identify accessor elements within a primitive.

All seven primitive modes support indexed and sequential vertices.
`POSITION`, `NORMAL`, `TANGENT`, `TEXCOORD_n` and `COLOR_n` are decoded with
normalization, strides, and sparse overrides. The builder retains unreferenced
authored vertices and per-primitive source associations for skin and morph
accessors. Missing triangle normals use flat normals. The per-vertex source
map for set zero is available through `sulfur_mesh_get_mappings`. Additional
sets expose their source map directly. Authored tangent handedness is retained
when normals are authored. Tangent generation for normal-textured primitives selects the
associated UV set and uses angle-weighted surface tangents. It groups
edge-connected corners with matching positions, normals, UVs, and orientation,
then uses shared remapping when one indexed vertex needs multiple frames.
A differential check against the MikkTSpace reference matched all 36
corners within 0.00001 for direction and exactly for handedness. The fixtures
covered welded vertices, mirrored UVs, angle weighting, UV seams, collapsed
UVs, and degenerate geometry. [MikkTSpace reference](https://github.com/mmikk/MikkTSpace/tree/3e895b49d05ea07e4c2133156cfa94369e19e409)

Phase 3 resolves section materials against the shared table while retaining each
authored mesh, primitive and material index. See the
[Phase 3 material and texture guide](gltf-phase3-api.md). Geometry origin maps and
source node IDs link the published resources to document inspection. Scene
conversion can retain a table of camera and skin indices and animation
channels for the selected nodes. The common model loader retains this table
with the Scene, so it remains available after the parsed document is released.
Subtract one from an authored Scene node ID to recover its zero-based glTF
node index.

### Scene selection and ownership

Pass `SULFUR_GLTF_NO_INDEX` to `sulfur_gltf_build_scene` to select the authored
default scene, with a fallback to the first scene. The common model loaders use
the same fallback when `gltf_scene_selection` is zero. Set that field to the
zero-based scene index plus one to select explicitly. Conversion visits only
the selected scene's reachable nodes and meshes. Empty scenes publish empty
native assets. Documents without scenes support inspection and mesh conversion and report
the absence of a scene when asked to publish one.

The converter registers each selected mesh once. Scene evaluates world
transforms from the authored local transforms. Matrix nodes translate
column-major values into Sulfur's row-major representation. Native scene
instances retain the Scene and its owned geometry until the final reference
is destroyed. The scene records glTF's right-handed axes and meters.

To build and verify the Linux SDK, run `./scripts/distribute`. Use
`--subsystem format` to stage Format and its dependencies. The SDK includes
the complete public header tree and the cgltf license. See the
[distribution instructions](technical-reference.md#linux-sdk-distribution) for
external application linking and verification.
