#ifndef SULFUR_MESH_H
#define SULFUR_MESH_H

#include <sulfur/appearance.h>
#include <sulfur/math/geometry.h>
#include <sulfur/math/transform.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_image sulfur_image;

typedef struct sulfur_mesh_section_source {
    uint32_t mesh, primitive, material, morph_target_count;
    bool present;
} sulfur_mesh_section_source;

typedef struct sulfur_mesh_section {
    const char *object;
    const char *group;
    union {
        sulfur_geometry_section geometry;
        struct {
            sulfur_mesh_topology topology;
            uint32_t first_index;
            uint32_t index_count;
        };
    };
    uint32_t material;
    bool double_sided;
    bool vertex_color_replaces_diffuse;
    bool vertex_alpha_replaces_opacity;
    bool unlit_uses_emissive;
    bool has_back_material;
    uint32_t back_material;
    bool single_sided;
    bool vertex_color_linear;
    bool material_sidedness;
    sulfur_mesh_section_source source;
} sulfur_mesh_section;

typedef sulfur_texture_channel sulfur_mesh_map_channel;
#define SULFUR_MESH_MAP_LUMINANCE SULFUR_TEXTURE_LUMINANCE
#define SULFUR_MESH_MAP_RED SULFUR_TEXTURE_RED
#define SULFUR_MESH_MAP_GREEN SULFUR_TEXTURE_GREEN
#define SULFUR_MESH_MAP_BLUE SULFUR_TEXTURE_BLUE
#define SULFUR_MESH_MAP_ALPHA SULFUR_TEXTURE_ALPHA

typedef enum sulfur_mesh_map_option {
    SULFUR_MESH_MAP_VALUE_RANGE = 1U,
    SULFUR_MESH_MAP_STRENGTH = 2U,
    SULFUR_MESH_MAP_NEAREST_U = 4U,
    SULFUR_MESH_MAP_NEAREST_V = 8U,
    SULFUR_MESH_MAP_REQUEST_RESOLUTION = 16U,
    SULFUR_MESH_MAP_DYNAMIC_IMAGE = 32U,
    SULFUR_MESH_MAP_REPLACE_BY_COMPONENTS = 64U,
} sulfur_mesh_map_option;

typedef enum sulfur_mesh_reflection_type {
    SULFUR_MESH_REFLECTION_SPHERE,
    SULFUR_MESH_REFLECTION_CUBE_RIGHT,
    SULFUR_MESH_REFLECTION_CUBE_LEFT,
    SULFUR_MESH_REFLECTION_CUBE_TOP,
    SULFUR_MESH_REFLECTION_CUBE_BOTTOM,
    SULFUR_MESH_REFLECTION_CUBE_FRONT,
    SULFUR_MESH_REFLECTION_CUBE_BACK,
    SULFUR_MESH_REFLECTION_COUNT,
} sulfur_mesh_reflection_type;

typedef struct sulfur_mesh_map {
    const char *path;
    uint32_t image;
    union {
        sulfur_texture_transform uv_transform;
        struct {
            sulfur_vec2f scale;
            sulfur_vec2f offset;
            sulfur_vec2f center;
            float rotation;
        };
    };
    bool clamp;
    bool flip_v;
    sulfur_mesh_map_channel channel;
    float value_base;
    float value_gain;
    float strength;
    float depth_scale;
    float depth_offset;
    uint32_t options;
    uint32_t requested_resolution;
    bool enabled;
    uint32_t texcoord_set;
    sulfur_texture_wrap wrap_u, wrap_v;
    bool replaces_color, replaces_alpha;
    sulfur_texture_sampler sampler;
    const char *texcoord_name;
    bool require_texcoord_name;
    const sulfur_texture_resource *texture;
} sulfur_mesh_map;

typedef sulfur_shading_model sulfur_mesh_shading;
#define SULFUR_MESH_SHADING_UNLIT SULFUR_SHADING_UNLIT
#define SULFUR_MESH_SHADING_DIFFUSE SULFUR_SHADING_LAMBERT
#define SULFUR_MESH_SHADING_SPECULAR SULFUR_SHADING_TRADITIONAL
#define SULFUR_MESH_SHADING_PBR SULFUR_SHADING_PBR

typedef sulfur_coverage sulfur_mesh_coverage;
#define SULFUR_MESH_COVERAGE_OPAQUE SULFUR_COVERAGE_OPAQUE
#define SULFUR_MESH_COVERAGE_MASKED SULFUR_COVERAGE_MASKED
#define SULFUR_MESH_COVERAGE_BLENDED SULFUR_COVERAGE_BLENDED

typedef struct sulfur_mesh_pbr_material {
    float metallic;
    float roughness;
    float specular_reflectance;
    float emissive_intensity;
    float occlusion;
    float normal_strength;
    sulfur_mesh_coverage coverage;
    float alpha_cutoff;
    bool double_sided;
    sulfur_mesh_map metallic_map;
    sulfur_mesh_map roughness_map;
    sulfur_mesh_map occlusion_map;
    sulfur_mesh_map emissive_map;
    sulfur_mesh_map normal_map;
    sulfur_pbr_layers layers;
    sulfur_mesh_map layer_maps[SULFUR_PBR_LAYER_MAP_COUNT];
} sulfur_mesh_pbr_material;

typedef struct sulfur_mesh_material {
    const char *name;
    sulfur_vec3f ambient;
    sulfur_vec3f diffuse;
    sulfur_vec3f specular;
    sulfur_vec3f emissive;
    float shininess;
    float opacity;
    sulfur_mesh_shading shading;
    /* Source illumination code when supplied by the importer. */
    uint32_t illumination;
    sulfur_mesh_map diffuse_map;
    sulfur_mesh_map opacity_map;
    sulfur_mesh_map bump_map;
    sulfur_mesh_pbr_material pbr;
    sulfur_mesh_map ambient_map;
    sulfur_mesh_map specular_map;
    sulfur_mesh_map shininess_map;
    sulfur_mesh_map emissive_map;
    sulfur_mesh_map normal_map;
    sulfur_mesh_map displacement_map;
    sulfur_mesh_map reflection_maps[SULFUR_MESH_REFLECTION_COUNT];
    sulfur_color_encoding color_encoding;
    sulfur_coverage coverage;
    float alpha_cutoff;
    float ambient_intensity;
    float normalized_shininess;
    bool coverage_explicit;
    bool double_sided;
    bool double_sided_explicit;
    bool ambient_intensity_explicit;
    bool ambient_uses_diffuse;
    bool normalized_shininess_explicit;
    bool ignore_shadows;
    bool unlit_emission_base;
} sulfur_mesh_material;

sulfur_mesh_map sulfur_mesh_map_default(void);
sulfur_status sulfur_mesh_map_set_texture(sulfur_mesh_map *map, const sulfur_texture_resource *texture);
sulfur_mesh_material sulfur_mesh_material_default(sulfur_shading_model shading);
sulfur_status sulfur_mesh_material_validate(const sulfur_mesh_material *material, uint32_t image_count);

typedef struct sulfur_mesh_image {
    const char *path;
    const sulfur_image *image;
    bool has_transparency, backdrop_only, material_mipmaps;
} sulfur_mesh_image;

const sulfur_image *sulfur_mesh_image_at(uint32_t index, const void *images);

typedef enum sulfur_mesh_attribute_kind {
    SULFUR_MESH_TEXCOORD,
    SULFUR_MESH_COLOR,
} sulfur_mesh_attribute_kind;

/* Texture coordinates are sulfur_vec2f and colors are sulfur_vec4f.
 * Source indices are optional. UINT32_MAX identifies an unauthored value. */
typedef struct sulfur_mesh_attribute_set {
    sulfur_mesh_attribute_kind kind;
    uint32_t set;
    const void *data;
    const uint32_t *source_indices;
    uint32_t count;
    const char *name;
} sulfur_mesh_attribute_set;

/* All arrays are borrowed. Optional vertex arrays may be NULL. A section or
 * map uses UINT32_MAX for the default material or an absent image. */
typedef struct sulfur_mesh_asset {
    union {
        sulfur_geometry_view geometry;
        struct {
            const sulfur_vec3f *positions;
            const sulfur_vec3f *normals;
            const sulfur_vec2f *texcoords;
            const sulfur_vec4f *colors;
            uint32_t vertex_count;
            const uint32_t *indices;
            uint32_t index_count;
            sulfur_mesh_bounds bounds;
            const sulfur_vec4f *tangents;
            const float *fog_depths;
        };
    };
    const sulfur_mesh_section *sections;
    uint32_t section_count;
    const sulfur_mesh_material *materials;
    uint32_t material_count;
    const sulfur_mesh_image *images;
    uint32_t image_count;
    const sulfur_mesh_attribute_set *attribute_sets;
    uint32_t attribute_set_count;
    const char *texcoord_name;
} sulfur_mesh_asset;

/* Direct arrays contain the additional sets. This accessor also resolves set zero. */
sulfur_status sulfur_mesh_asset_get_attribute_set(const sulfur_mesh_asset *asset, sulfur_mesh_attribute_kind kind,
    uint32_t set, sulfur_mesh_attribute_set *attribute);

sulfur_status sulfur_mesh_material_validate_texcoords(const sulfur_mesh_material *material, const sulfur_mesh_asset *asset,
    const sulfur_mesh_section *section);
sulfur_status sulfur_mesh_asset_get_named_texcoords(const sulfur_mesh_asset *asset, const char *name,
    sulfur_mesh_attribute_set *attribute);

/* Compact selected runs in place and return original face and corner indices. */
sulfur_status sulfur_mesh_compact_polygon_runs(uint32_t *vertices, uint32_t *corner_count,
    uint32_t *sizes, uint32_t *run_count, const bool *keep, uint32_t *faces, uint32_t *corners);

sulfur_status sulfur_mesh_rebase_f64_to_f32(const double *xyz, uint32_t count,
    const uint32_t *indices, uint32_t index_count, sulfur_vec3d *origin, sulfur_vec3f *positions);
sulfur_status sulfur_mesh_asset_from_primitive(const sulfur_primitive_mesh *mesh, sulfur_mesh_section *sections,
                                              uint32_t section_capacity, sulfur_mesh_asset *asset);

typedef struct sulfur_mesh sulfur_mesh;
typedef struct sulfur_mesh_builder sulfur_mesh_builder;

typedef enum sulfur_mesh_attribute_rate {
    SULFUR_MESH_ATTRIBUTE_VERTEX,
    SULFUR_MESH_ATTRIBUTE_CORNER,
    SULFUR_MESH_ATTRIBUTE_FACE,
    SULFUR_MESH_ATTRIBUTE_CONSTANT,
    SULFUR_MESH_ATTRIBUTE_RUN,
} sulfur_mesh_attribute_rate;

typedef struct sulfur_mesh_attribute {
    const void *data;
    size_t byte_count;
    size_t stride;
    size_t offset;
    uint32_t count;
    sulfur_mesh_attribute_rate rate;
    const uint32_t *indices;
    uint32_t index_count;
} sulfur_mesh_attribute;

typedef enum sulfur_mesh_input_topology {
    SULFUR_MESH_INPUT_TRIANGLES,
    SULFUR_MESH_INPUT_TRIANGLE_STRIP,
    SULFUR_MESH_INPUT_TRIANGLE_FAN,
    SULFUR_MESH_INPUT_POLYGONS,
    SULFUR_MESH_INPUT_LINES,
    SULFUR_MESH_INPUT_LINE_STRIP,
    SULFUR_MESH_INPUT_LINE_LOOP,
    SULFUR_MESH_INPUT_POINTS,
} sulfur_mesh_input_topology;

typedef enum sulfur_mesh_deduplication {
    SULFUR_MESH_DEDUP_EXACT,
    SULFUR_MESH_DEDUP_NONE,
    SULFUR_MESH_DEDUP_SOURCE,
    SULFUR_MESH_DEDUP_WELD,
} sulfur_mesh_deduplication;

typedef enum sulfur_mesh_normal_mode {
    SULFUR_MESH_NORMAL_KEEP,
    SULFUR_MESH_NORMAL_MISSING_FLAT,
    SULFUR_MESH_NORMAL_MISSING_SMOOTH,
    SULFUR_MESH_NORMAL_RECALCULATE_FLAT,
    SULFUR_MESH_NORMAL_RECALCULATE_SMOOTH,
} sulfur_mesh_normal_mode;

typedef struct sulfur_mesh_vertex_source {
    uint32_t position;
    uint32_t control_point;
    uint32_t skin;
    uint32_t morph;
    uint32_t boundary;
} sulfur_mesh_vertex_source;

typedef struct sulfur_mesh_corner_source {
    uint32_t batch;
    uint32_t corner;
    uint32_t face;
} sulfur_mesh_corner_source;

typedef struct sulfur_mesh_input_attribute_set {
    sulfur_mesh_attribute_kind kind;
    uint32_t set;
    sulfur_mesh_attribute attribute;
    const char *name;
} sulfur_mesh_input_attribute_set;

typedef struct sulfur_mesh_batch {
    sulfur_mesh_attribute positions;
    sulfur_mesh_attribute normals;
    sulfur_mesh_attribute texcoords;
    sulfur_mesh_attribute colors;
    sulfur_mesh_attribute tangents;
    const uint32_t *vertices;
    uint32_t corner_count;
    const uint32_t *polygon_sizes;
    uint32_t polygon_count;
    const uint32_t *face_ids;
    const uint32_t *smoothing_groups;
    uint32_t face_count;
    const sulfur_mesh_vertex_source *position_sources;
    uint32_t position_source_count;
    sulfur_mesh_input_topology topology;
    const char *object;
    const char *group;
    uint32_t material;
    uint32_t section_identity;
    bool reverse_winding;
    const uint32_t *run_sizes;
    uint32_t run_count;
    bool map_faces_to_runs;
    const sulfur_mesh_input_attribute_set *attribute_sets;
    uint32_t attribute_set_count;
    sulfur_mesh_section_source source;
} sulfur_mesh_batch;

typedef struct sulfur_mesh_limits {
    uint32_t max_source_vertices;
    uint32_t max_vertices;
    uint32_t max_indices;
    uint32_t max_polygon_size;
    uint32_t max_sections;
    size_t max_temporary_bytes;
    size_t max_retained_bytes;
    uint64_t max_work;
    uint64_t max_polygon_work;
} sulfur_mesh_limits;

typedef void (*sulfur_mesh_polygon_report)(uint32_t face, const sulfur_polygon_result *result, bool omitted, void *user);

typedef struct sulfur_mesh_build_options {
    sulfur_mesh_limits limits;
    sulfur_mesh_deduplication deduplication;
    sulfur_mesh_normal_mode normals;
    double crease_radians;
    double weld_tolerance;
    double polygon_planarity;
    bool combine_sections;
    bool preserve_position_ids;
    bool retain_attribute_origins;
    bool reject_degenerate_primitives;
    bool smooth_by_position;
    bool preserve_corner_order;
    bool preserve_unreferenced_vertices;
    sulfur_polygon_policy polygon_policy;
    bool recover_polygon_closure;
    bool skip_invalid_polygon_faces;
    sulfur_mesh_polygon_report report_polygon;
    void *polygon_user;
    bool (*polygon_cancelled)(void *user);
    void *polygon_cancel_user;
} sulfur_mesh_build_options;

typedef struct sulfur_mesh_memory {
    size_t retained_bytes;
    size_t peak_temporary_bytes;
} sulfur_mesh_memory;

typedef struct sulfur_mesh_edit {
    union {
        sulfur_geometry_vertices vertices;
        struct {
            sulfur_vec3f *positions;
            sulfur_vec3f *normals;
            sulfur_vec2f *texcoords;
            sulfur_vec4f *colors;
            sulfur_vec4f *tangents;
        };
    };
    uint32_t *indices;
    sulfur_mesh_section *sections;
} sulfur_mesh_edit;

typedef struct sulfur_mesh_vertex_origin {
    uint32_t batch;
    uint32_t position, normal, texcoord, color, tangent;
} sulfur_mesh_vertex_origin;

typedef struct sulfur_mesh_mappings {
    const sulfur_mesh_vertex_source *vertices;
    const sulfur_mesh_corner_source *corners;
    const uint32_t *section_identities;
    const sulfur_vec4f *tangents;
    uint32_t vertex_count;
    uint32_t corner_count;
    uint32_t section_count;
    const sulfur_mesh_vertex_origin *attribute_origins;
    const uint32_t *normal_domains;
} sulfur_mesh_mappings;

/* Maps retained primitive sources into Mesh identities. Free the allocation
 * returned in storage after the mappings are no longer in use. */
sulfur_status sulfur_mesh_map_primitive_sources(const sulfur_primitive_mesh *mesh, size_t limit,
    sulfur_mesh_mappings *mappings, void **storage, size_t *bytes);

/* Check authored polygon faces against updated positions in the mesh's render vertex order.
 * The mesh must come from a polygon batch with distinct face IDs. Invalid geometry returns INVALID_PROGRAM. */
sulfur_status sulfur_mesh_validate_polygon_positions(const sulfur_mesh *mesh, const sulfur_vec3f *positions,
    uint32_t vertex_count, bool reverse_winding);
/* Refresh generated normal domains after polygon positions change. Authored normals are copied from current_normals. */
sulfur_status sulfur_mesh_deformed_normals(const sulfur_mesh *mesh, const sulfur_vec3f *positions,
    const sulfur_vec3f *current_normals, sulfur_vec3f *normals, uint32_t count);
sulfur_status sulfur_mesh_map_sparse_offsets(const sulfur_mesh_mappings *mappings, uint32_t source_count,
    const int32_t *indices, size_t index_count, const double *deltas, size_t delta_count,
    sulfur_mat4d to_mesh, sulfur_vec3f *source_scratch, sulfur_vec3f *positions);

typedef enum sulfur_mesh_vector_mapping {
    SULFUR_MESH_VECTOR_POSITION,
    SULFUR_MESH_VECTOR_NORMAL,
    SULFUR_MESH_VECTOR_UNIT_NORMAL,
} sulfur_mesh_vector_mapping;

sulfur_status sulfur_mesh_map_vertex_vectors_ex(const sulfur_mesh_mappings *mappings, const double *source,
    size_t source_count, sulfur_mesh_vector_mapping kind, sulfur_vec3d origin, const sulfur_vec3f *fallback,
    sulfur_vec3f *output, uint32_t count);

sulfur_status sulfur_mesh_map_vertex_vectors(const sulfur_mesh *mesh, const double *source, size_t source_count,
    bool normal, sulfur_vec3d origin, sulfur_vec3f *output, uint32_t count);
sulfur_status sulfur_mesh_deformed_polygon_normals(const sulfur_mesh *mesh, const sulfur_vec3f *positions,
    const sulfur_vec3f *current_normals, sulfur_vec3f *normals, uint32_t count);

typedef enum sulfur_mesh_validation_check {
    SULFUR_MESH_CHECK_BOUNDS = 1U,
    SULFUR_MESH_CHECK_GEOMETRY = 2U,
} sulfur_mesh_validation_check;

typedef struct sulfur_mesh_attribute_lengths {
    uint32_t positions, normals, texcoords, colors;
    uint32_t tangents, fog_depths;
} sulfur_mesh_attribute_lengths;

typedef struct sulfur_mesh_quality {
    uint32_t degenerate_triangles;
    uint32_t unreferenced_vertices;
    uint32_t duplicate_vertices;
    uint32_t inconsistent_edges;
    uint32_t nonmanifold_edges;
    uint32_t boundary_edges;
    uint32_t degenerate_lines;
} sulfur_mesh_quality;

typedef struct sulfur_mesh_validation {
    uint32_t checks;
    const sulfur_mesh_attribute_lengths *lengths;
    const sulfur_mesh_mappings *mappings;
} sulfur_mesh_validation;

sulfur_status sulfur_mesh_builder_create(const sulfur_mesh_build_options *options,
    const sulfur_mesh_material *materials, uint32_t material_count,
    const sulfur_mesh_image *images, uint32_t image_count, sulfur_mesh_builder **builder);
sulfur_status sulfur_mesh_builder_append(sulfur_mesh_builder *builder, const sulfur_mesh_batch *batch);
sulfur_status sulfur_mesh_builder_get_memory(const sulfur_mesh_builder *builder, size_t *temporary_bytes,
    sulfur_mesh_memory *memory);
sulfur_status sulfur_mesh_builder_finish(sulfur_mesh_builder *builder, sulfur_mesh **mesh);
void sulfur_mesh_builder_destroy(sulfur_mesh_builder *builder);
sulfur_status sulfur_mesh_build(const sulfur_mesh_batch *batch, const sulfur_mesh_build_options *options,
    const sulfur_mesh_material *materials, uint32_t material_count,
    const sulfur_mesh_image *images, uint32_t image_count, sulfur_mesh **mesh);
sulfur_status sulfur_mesh_copy(const sulfur_mesh_asset *asset, const sulfur_mesh_mappings *mappings,
    const sulfur_mesh_limits *limits, sulfur_mesh **mesh);
const sulfur_mesh_asset *sulfur_mesh_view(const sulfur_mesh *mesh);
sulfur_status sulfur_mesh_share_materials(sulfur_mesh *mesh, const sulfur_mesh_material *materials,
    uint32_t material_count, const sulfur_mesh_image *images, uint32_t image_count,
    void *resource, void (*release)(void *));
sulfur_status sulfur_mesh_set_fog_depths(sulfur_mesh *mesh, const float *depths, uint32_t count);
sulfur_status sulfur_mesh_get_mappings(const sulfur_mesh *mesh, sulfur_mesh_mappings *mappings);
sulfur_status sulfur_mesh_get_edit(sulfur_mesh *mesh, sulfur_mesh_edit *edit);
sulfur_status sulfur_mesh_get_memory(const sulfur_mesh *mesh, sulfur_mesh_memory *memory);
void sulfur_mesh_destroy(sulfur_mesh *mesh);

bool sulfur_mesh_section_valid(const sulfur_mesh_asset *asset, const sulfur_mesh_section *section);
bool sulfur_mesh_sections_compatible(const sulfur_mesh_section *first, const sulfur_mesh_section *second);
sulfur_status sulfur_mesh_asset_recalculate_bounds(sulfur_mesh_asset *asset);
sulfur_status sulfur_mesh_asset_validate(const sulfur_mesh_asset *asset, const sulfur_mesh_validation *validation,
    sulfur_mesh_quality *quality);
sulfur_status sulfur_mesh_recalculate_bounds(sulfur_mesh *mesh);
/* The optional selection has one UV set per section. UINT32_MAX skips a section.
 * With no selection, triangle sections use set zero. The optional returned map
 * is indexed by the new vertex index and is released by the caller with free(). */
sulfur_status sulfur_mesh_generate_tangents(sulfur_mesh *mesh, const uint32_t *section_uv_sets,
    uint32_t section_count, bool preserve_authored, uint32_t **new_to_old);
sulfur_status sulfur_mesh_generate_normals(sulfur_mesh *mesh, sulfur_mesh_normal_mode mode, double crease_radians,
    const uint32_t *smoothing_groups, size_t group_count, uint32_t **new_to_old);
sulfur_status sulfur_mesh_remove_unreferenced(sulfur_mesh *mesh, uint32_t **old_to_new);
sulfur_status sulfur_mesh_deduplicate(sulfur_mesh *mesh, sulfur_mesh_deduplication policy, double tolerance,
    uint32_t **old_to_new);
sulfur_status sulfur_mesh_remap_vertices(sulfur_mesh *mesh, const uint32_t *new_to_old, uint32_t count);
sulfur_status sulfur_mesh_combine_sections(sulfur_mesh *mesh);
sulfur_status sulfur_mesh_reverse_winding(sulfur_mesh *mesh);
sulfur_status sulfur_mesh_transform(sulfur_mesh *mesh, sulfur_mat4f transform);

#ifdef __cplusplus
}
#endif
#endif
