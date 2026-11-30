#ifndef SULFUR_FORMAT_MODEL_H
#define SULFUR_FORMAT_MODEL_H

#include <sulfur/format/fbx.h>
#include <sulfur/format/obj.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_model sulfur_model;

typedef enum sulfur_model_format {
    SULFUR_MODEL_AUTO,
    SULFUR_MODEL_OBJ,
    SULFUR_MODEL_FBX,
} sulfur_model_format;

typedef struct sulfur_model_config {
    sulfur_model_format format;
    const sulfur_obj_config *obj;
    const sulfur_fbx_config *fbx;
    sulfur_asset_resolve_fn resolve;
    void *resolve_user;
} sulfur_model_config;

typedef struct sulfur_model_diagnostic {
    sulfur_model_format format;
    sulfur_obj_diagnostic obj;
    sulfur_fbx_diagnostic fbx;
} sulfur_model_diagnostic;

sulfur_status sulfur_model_load_file(const char *path, const sulfur_model_config *config,
    sulfur_model_diagnostic *diagnostic, sulfur_model **model);
sulfur_status sulfur_model_load_memory(const void *data, size_t size, const char *source_name,
    const sulfur_model_config *config, sulfur_model_diagnostic *diagnostic, sulfur_model **model);
const sulfur_scene_asset *sulfur_model_get_scene(const sulfur_model *model);
void sulfur_model_destroy(sulfur_model *model);

typedef struct sulfur_primitive_mesh {
    sulfur_mesh_asset asset;
    sulfur_vec3f *positions;
    sulfur_vec3f *normals;
    sulfur_vec2f *texcoords;
    sulfur_vec4f *colors;
    sulfur_vec4f *tangents;
    uint32_t *indices;
    sulfur_mesh_section *sections;
} sulfur_primitive_mesh;

typedef struct sulfur_primitive_options {
    bool vertex_colors;
    sulfur_vec4f color;
    bool tangents;
} sulfur_primitive_options;

typedef enum sulfur_box_faces {
    SULFUR_BOX_POSITIVE_X = 1U << 0,
    SULFUR_BOX_NEGATIVE_X = 1U << 1,
    SULFUR_BOX_POSITIVE_Y = 1U << 2,
    SULFUR_BOX_NEGATIVE_Y = 1U << 3,
    SULFUR_BOX_POSITIVE_Z = 1U << 4,
    SULFUR_BOX_NEGATIVE_Z = 1U << 5,
    SULFUR_BOX_ALL_FACES = 63U,
} sulfur_box_faces;

typedef struct sulfur_primitive_box_desc {
    float width, height, depth;
    uint32_t x_segments, y_segments, z_segments;
    uint32_t faces;
} sulfur_primitive_box_desc;

typedef enum sulfur_revolved_surfaces {
    SULFUR_REVOLVED_SIDE = 1U,
    SULFUR_REVOLVED_TOP = 2U,
    SULFUR_REVOLVED_BOTTOM = 4U,
    SULFUR_REVOLVED_ALL_SURFACES = 7U,
} sulfur_revolved_surfaces;

typedef struct sulfur_primitive_frustum_desc {
    float bottom_radius, top_radius, height;
    uint32_t radial_segments, vertical_segments;
    uint32_t surfaces;
} sulfur_primitive_frustum_desc;

typedef struct sulfur_primitive_plane_desc {
    float width, height;
    uint32_t x_segments, y_segments;
    sulfur_vec3f normal, up;
    bool double_sided;
} sulfur_primitive_plane_desc;

typedef struct sulfur_primitive_disk_desc {
    float inner_radius, outer_radius;
    uint32_t radial_segments, angular_segments;
    double start_angle, end_angle;
} sulfur_primitive_disk_desc;

typedef enum sulfur_elevation_diagonal {
    SULFUR_ELEVATION_DIAGONAL_FORWARD,
    SULFUR_ELEVATION_DIAGONAL_BACKWARD,
    SULFUR_ELEVATION_DIAGONAL_ALTERNATING,
} sulfur_elevation_diagonal;

typedef struct sulfur_primitive_elevation_desc {
    const float *samples;
    size_t sample_count;
    const sulfur_vec4f *colors;
    size_t color_count;
    uint32_t columns, rows;
    float spacing_x, spacing_z;
    float height_scale;
    sulfur_elevation_diagonal diagonal;
    bool flat_normals;
} sulfur_primitive_elevation_desc;

sulfur_status sulfur_primitive_box(const sulfur_primitive_box_desc *desc,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh);
sulfur_status sulfur_primitive_sphere(float radius, uint32_t longitude, uint32_t latitude,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh);
sulfur_status sulfur_primitive_ellipsoid(sulfur_vec3f radii, uint32_t longitude, uint32_t latitude,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh);
sulfur_status sulfur_primitive_cylinder(float radius, float height, uint32_t radial_segments,
    uint32_t vertical_segments, uint32_t surfaces, const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh);
sulfur_status sulfur_primitive_cone(float radius, float height, uint32_t radial_segments,
    uint32_t vertical_segments, uint32_t surfaces, const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh);
sulfur_status sulfur_primitive_frustum(const sulfur_primitive_frustum_desc *desc,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh);
sulfur_status sulfur_primitive_plane(const sulfur_primitive_plane_desc *desc,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh);
sulfur_status sulfur_primitive_disk(const sulfur_primitive_disk_desc *desc,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh);
sulfur_status sulfur_primitive_torus(float major_radius, float minor_radius, uint32_t major_segments,
    uint32_t minor_segments, const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh);
sulfur_status sulfur_primitive_capsule(float radius, float cylinder_height, uint32_t radial_segments,
    uint32_t hemisphere_segments, const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh);
sulfur_status sulfur_primitive_elevation_grid(const sulfur_primitive_elevation_desc *desc,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh);
sulfur_status sulfur_primitive_mesh_update_bounds(sulfur_primitive_mesh *mesh);
void sulfur_primitive_mesh_destroy(sulfur_primitive_mesh *mesh);

#ifdef __cplusplus
}
#endif

#endif
