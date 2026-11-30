#ifndef SULFUR_FORMAT_MESH_H
#define SULFUR_FORMAT_MESH_H

#include <sulfur/format/image.h>
#include <sulfur/math/geometry.h>
#include <sulfur/math/transform.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum sulfur_mesh_topology {
    SULFUR_MESH_TRIANGLES,
    SULFUR_MESH_LINES,
    SULFUR_MESH_POINTS,
} sulfur_mesh_topology;

typedef struct sulfur_mesh_section {
    const char *object;
    const char *group;
    sulfur_mesh_topology topology;
    uint32_t first_index;
    uint32_t index_count;
    uint32_t material;
} sulfur_mesh_section;

typedef enum sulfur_mesh_map_channel {
    SULFUR_MESH_MAP_LUMINANCE,
    SULFUR_MESH_MAP_RED,
    SULFUR_MESH_MAP_GREEN,
    SULFUR_MESH_MAP_BLUE,
    SULFUR_MESH_MAP_ALPHA,
} sulfur_mesh_map_channel;

typedef struct sulfur_mesh_map {
    const char *path;
    uint32_t image;
    sulfur_vec2f offset;
    sulfur_vec2f scale;
    bool clamp;
    bool flip_v;
    sulfur_mesh_map_channel channel;
} sulfur_mesh_map;

typedef enum sulfur_mesh_shading {
    SULFUR_MESH_SHADING_UNLIT,
    SULFUR_MESH_SHADING_DIFFUSE,
    SULFUR_MESH_SHADING_SPECULAR,
    SULFUR_MESH_SHADING_PBR,
} sulfur_mesh_shading;

typedef enum sulfur_mesh_coverage {
    SULFUR_MESH_COVERAGE_OPAQUE,
    SULFUR_MESH_COVERAGE_MASKED,
    SULFUR_MESH_COVERAGE_BLENDED,
} sulfur_mesh_coverage;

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
} sulfur_mesh_material;

typedef struct sulfur_mesh_image {
    const char *path;
    const sulfur_image *image;
    bool has_transparency;
} sulfur_mesh_image;

/* All arrays are borrowed. Optional vertex arrays may be NULL. A section or
 * map uses UINT32_MAX for the default material or an absent image. */
typedef struct sulfur_mesh_asset {
    const sulfur_vec3f *positions;
    const sulfur_vec3f *normals;
    const sulfur_vec2f *texcoords;
    const sulfur_vec4f *colors;
    uint32_t vertex_count;
    const uint32_t *indices;
    uint32_t index_count;
    const sulfur_mesh_section *sections;
    uint32_t section_count;
    const sulfur_mesh_material *materials;
    uint32_t material_count;
    const sulfur_mesh_image *images;
    uint32_t image_count;
    sulfur_mesh_bounds bounds;
} sulfur_mesh_asset;

typedef struct sulfur_mesh sulfur_mesh;
typedef struct sulfur_mesh_builder sulfur_mesh_builder;

typedef enum sulfur_mesh_attribute_rate {
    SULFUR_MESH_ATTRIBUTE_VERTEX,
    SULFUR_MESH_ATTRIBUTE_CORNER,
    SULFUR_MESH_ATTRIBUTE_FACE,
    SULFUR_MESH_ATTRIBUTE_CONSTANT,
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
} sulfur_mesh_limits;

typedef struct sulfur_mesh_build_options {
    sulfur_mesh_limits limits;
    sulfur_mesh_deduplication deduplication;
    sulfur_mesh_normal_mode normals;
    double crease_radians;
    double weld_tolerance;
    bool combine_sections;
    bool preserve_position_ids;
} sulfur_mesh_build_options;

typedef struct sulfur_mesh_memory {
    size_t retained_bytes;
    size_t peak_temporary_bytes;
} sulfur_mesh_memory;

typedef struct sulfur_mesh_edit {
    sulfur_vec3f *positions;
    sulfur_vec3f *normals;
    sulfur_vec2f *texcoords;
    sulfur_vec4f *colors;
    sulfur_vec4f *tangents;
    uint32_t *indices;
    sulfur_mesh_section *sections;
} sulfur_mesh_edit;

typedef struct sulfur_mesh_mappings {
    const sulfur_mesh_vertex_source *vertices;
    const sulfur_mesh_corner_source *corners;
    const uint32_t *section_identities;
    const sulfur_vec4f *tangents;
    uint32_t vertex_count;
    uint32_t corner_count;
    uint32_t section_count;
} sulfur_mesh_mappings;

typedef enum sulfur_mesh_validation_check {
    SULFUR_MESH_CHECK_BOUNDS = 1U,
    SULFUR_MESH_CHECK_GEOMETRY = 2U,
} sulfur_mesh_validation_check;

typedef struct sulfur_mesh_attribute_lengths {
    uint32_t positions, normals, texcoords, colors;
} sulfur_mesh_attribute_lengths;

typedef struct sulfur_mesh_quality {
    uint32_t degenerate_triangles;
    uint32_t unreferenced_vertices;
    uint32_t duplicate_vertices;
    uint32_t inconsistent_edges;
    uint32_t nonmanifold_edges;
    uint32_t boundary_edges;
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
sulfur_status sulfur_mesh_builder_finish(sulfur_mesh_builder *builder, sulfur_mesh **mesh);
void sulfur_mesh_builder_destroy(sulfur_mesh_builder *builder);
sulfur_status sulfur_mesh_build(const sulfur_mesh_batch *batch, const sulfur_mesh_build_options *options,
    const sulfur_mesh_material *materials, uint32_t material_count,
    const sulfur_mesh_image *images, uint32_t image_count, sulfur_mesh **mesh);
sulfur_status sulfur_mesh_copy(const sulfur_mesh_asset *asset, const sulfur_mesh_mappings *mappings,
    const sulfur_mesh_limits *limits, sulfur_mesh **mesh);
const sulfur_mesh_asset *sulfur_mesh_view(const sulfur_mesh *mesh);
sulfur_status sulfur_mesh_get_mappings(const sulfur_mesh *mesh, sulfur_mesh_mappings *mappings);
sulfur_status sulfur_mesh_get_edit(sulfur_mesh *mesh, sulfur_mesh_edit *edit);
sulfur_status sulfur_mesh_get_memory(const sulfur_mesh *mesh, sulfur_mesh_memory *memory);
void sulfur_mesh_destroy(sulfur_mesh *mesh);

bool sulfur_mesh_sections_compatible(const sulfur_mesh_section *first, const sulfur_mesh_section *second);
sulfur_status sulfur_mesh_asset_recalculate_bounds(sulfur_mesh_asset *asset);
sulfur_status sulfur_mesh_asset_validate(const sulfur_mesh_asset *asset, const sulfur_mesh_validation *validation,
    sulfur_mesh_quality *quality);
sulfur_status sulfur_mesh_recalculate_bounds(sulfur_mesh *mesh);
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
