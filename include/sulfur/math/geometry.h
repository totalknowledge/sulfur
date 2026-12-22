#ifndef SULFUR_MATH_GEOMETRY_H
#define SULFUR_MATH_GEOMETRY_H

#include <sulfur/math/matrix.h>
#include <sulfur/math/types.h>
#include <sulfur/math/vector.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum sulfur_sample_shape {
    SULFUR_SAMPLE_POINT,
    SULFUR_SAMPLE_LINE,
    SULFUR_SAMPLE_BOX,
    SULFUR_SAMPLE_SPHERE,
    SULFUR_SAMPLE_CONE,
    SULFUR_SAMPLE_DISC,
} sulfur_sample_shape;

sulfur_vec3d sulfur_sample_shape_f64(sulfur_sample_shape shape, sulfur_vec3d dimensions, sulfur_vec3d uniform);
sulfur_vec3d sulfur_sample_solid_angle_f64(sulfur_vec3d unit_axis, double cosine_spread, sulfur_vec2d uniform);
sulfur_vec3d sulfur_sample_planar_angle_f64(sulfur_vec3d axis, double spread, double uniform);

typedef struct sulfur_rayf {
    sulfur_vec3f origin;
    sulfur_vec3f direction;
} sulfur_rayf;

typedef struct sulfur_rayd {
    sulfur_vec3d origin;
    sulfur_vec3d direction;
} sulfur_rayd;

typedef struct sulfur_trianglef {
    sulfur_vec3f v0;
    sulfur_vec3f v1;
    sulfur_vec3f v2;
} sulfur_trianglef;

typedef struct sulfur_surface_normal_description {
    const sulfur_vec3f *positions;
    uint32_t vertex_count;
    const uint32_t *indices;
    uint32_t index_count;
    const uint32_t *position_ids;
    const uint32_t *face_ids;
    bool smooth;
    double crease_radians;
    const bool *smooth_faces;
    const uint32_t *smoothing_groups;
    const uint32_t *position_domains;
    bool allow_degenerate;
    bool smooth_by_position;
} sulfur_surface_normal_description;

typedef struct sulfur_surface_normals {
    sulfur_vec3f *normals;
    uint32_t *source_vertices;
    uint32_t *indices;
    uint32_t vertex_count;
    uint32_t index_count;
} sulfur_surface_normals;

bool sulfur_point_on_segment_f32(sulfur_vec2f point, sulfur_vec2f start, sulfur_vec2f end);

typedef struct sulfur_polygon_description {
    const float *positions;
    const uint32_t *contour_vertex_counts;
    uint32_t contour_count;
} sulfur_polygon_description;

sulfur_status sulfur_polygon_triangulate_f32(const sulfur_polygon_description *desc,
    uint32_t **indices, uint32_t *index_count);
sulfur_status sulfur_polygon_triangulate_3d_f32(const sulfur_vec3f *points, uint32_t count,
    uint32_t *indices, sulfur_vec3d *area);
sulfur_status sulfur_polygon_triangulate_3d_with_tolerance_f32(const sulfur_vec3f *points,uint32_t count,
    double relative_planarity,uint32_t *indices,sulfur_vec3d *area);

typedef enum sulfur_polygon_policy {
    SULFUR_POLYGON_PLANAR,
    SULFUR_POLYGON_NONPLANAR,
} sulfur_polygon_policy;

typedef enum sulfur_polygon_failure {
    SULFUR_POLYGON_VALID,
    SULFUR_POLYGON_NONFINITE,
    SULFUR_POLYGON_TOO_FEW_VERTICES,
    SULFUR_POLYGON_REPEATED_VERTEX,
    SULFUR_POLYGON_ZERO_AREA,
    SULFUR_POLYGON_INTERSECTING_BOUNDARY,
    SULFUR_POLYGON_NONPLANAR_BOUNDARY,
    SULFUR_POLYGON_INVALID_PROJECTION,
    SULFUR_POLYGON_NO_TRIANGULATION,
    SULFUR_POLYGON_WORK_LIMIT,
    SULFUR_POLYGON_MEMORY_LIMIT,
    SULFUR_POLYGON_ALLOCATION_FAILED,
    SULFUR_POLYGON_INDEX_CAPACITY,
    SULFUR_POLYGON_CANCELLED,
    SULFUR_POLYGON_ATTRIBUTE_CONFLICT,
} sulfur_polygon_failure;

typedef struct sulfur_polygon_options {
    sulfur_polygon_policy policy;
    double relative_planarity;
    uint64_t max_work;
    size_t max_temporary_bytes;
    bool remove_closing_vertex;
    bool (*cancelled)(void *user);
    void *cancel_user;
    const uint32_t *existing_indices;
    uint32_t existing_index_count;
} sulfur_polygon_options;

typedef struct sulfur_polygon_result {
    sulfur_polygon_failure failure;
    uint32_t index_count, projection_attempts;
    bool nonplanar, removed_closing_vertex;
    sulfur_vec3d area;
    double planarity_deviation, relative_deviation;
    uint64_t work;
    size_t peak_temporary_bytes;
} sulfur_polygon_result;

sulfur_status sulfur_polygon_triangulate_3d_ex_f32(const sulfur_vec3f *points, uint32_t count,
    const sulfur_polygon_options *options, uint32_t *indices, uint32_t capacity, sulfur_polygon_result *result);
sulfur_status sulfur_polygon_triangulate_3d_ex_f64(const sulfur_vec3d *points, uint32_t count,
    const sulfur_polygon_options *options, uint32_t *indices, uint32_t capacity, sulfur_polygon_result *result);
const char *sulfur_polygon_failure_string(sulfur_polygon_failure failure);
sulfur_status sulfur_face_area_f32(const sulfur_vec3f *points, size_t count, sulfur_vec3d *area);
sulfur_status sulfur_face_normal_f32(const sulfur_vec3f *points, size_t count,
                                     sulfur_vec3f *normal);
sulfur_status sulfur_surface_normals_generate(const sulfur_surface_normal_description *desc,
                                              sulfur_surface_normals *normals);
void sulfur_surface_normals_destroy(sulfur_surface_normals *normals);

typedef struct sulfur_triangled {
    sulfur_vec3d v0;
    sulfur_vec3d v1;
    sulfur_vec3d v2;
} sulfur_triangled;

typedef struct sulfur_spheref {
    sulfur_vec3f center;
    float radius;
} sulfur_spheref;

typedef struct sulfur_sphered {
    sulfur_vec3d center;
    double radius;
} sulfur_sphered;

typedef struct sulfur_sphere_hitf {
    float t;
    uint32_t hit_count;
    uint32_t closest_sphere;
} sulfur_sphere_hitf;

typedef struct sulfur_sphere_hitd {
    double t;
    uint32_t hit_count;
    uint32_t closest_sphere;
} sulfur_sphere_hitd;

typedef struct sulfur_nearest_hitf {
    float distance;
    uint32_t point_index;
} sulfur_nearest_hitf;

typedef struct sulfur_nearest_hitd {
    double distance;
    uint32_t point_index;
} sulfur_nearest_hitd;

sulfur_status sulfur_nearest_neighbors_f32(sulfur_math_context *context,
                                           const sulfur_vec3f *points, uint32_t point_count,
                                           const sulfur_vec3f *queries, uint64_t query_count,
                                           sulfur_nearest_hitf *hits);
sulfur_status sulfur_nearest_neighbors_f64(sulfur_math_context *context,
                                           const sulfur_vec3d *points, uint32_t point_count,
                                           const sulfur_vec3d *queries, uint64_t query_count,
                                           sulfur_nearest_hitd *hits);

bool sulfur_ray_intersect_sphere_f32(sulfur_rayf ray, sulfur_spheref sphere, float *t_out);
bool sulfur_ray_intersect_sphere_f64(sulfur_rayd ray, sulfur_sphered sphere, double *t_out);
sulfur_status sulfur_ray_intersect_spheres_f32(sulfur_math_context *context,
                                               const sulfur_rayf *rays, uint64_t ray_count,
                                               const sulfur_spheref *spheres,
                                               uint32_t sphere_count,
                                               sulfur_sphere_hitf *hits);
sulfur_status sulfur_ray_intersect_spheres_f64(sulfur_math_context *context,
                                               const sulfur_rayd *rays, uint64_t ray_count,
                                               const sulfur_sphered *spheres,
                                               uint32_t sphere_count,
                                               sulfur_sphere_hitd *hits);

typedef struct sulfur_ray_hitf {
    float t;
    float u;
    float v;
    uint32_t hit_count;
    uint32_t closest_triangle;
} sulfur_ray_hitf;

typedef struct sulfur_ray_hitd {
    double t;
    double u;
    double v;
    uint32_t hit_count;
    uint32_t closest_triangle;
} sulfur_ray_hitd;

bool sulfur_ray_intersect_triangle_f32(sulfur_rayf ray, sulfur_trianglef tri,
                                       float *t_out, float *u_out, float *v_out);
bool sulfur_ray_intersect_triangle_f64(sulfur_rayd ray, sulfur_triangled tri,
                                       double *t_out, double *u_out, double *v_out);

sulfur_status sulfur_ray_intersect_triangles_f32(sulfur_math_context *context,
                                                 const sulfur_rayf *rays, uint64_t ray_count,
                                                 const sulfur_trianglef *triangles,
                                                 uint32_t triangle_count,
                                                 sulfur_ray_hitf *hits);
sulfur_status sulfur_ray_intersect_triangles_f64(sulfur_math_context *context,
                                                 const sulfur_rayd *rays, uint64_t ray_count,
                                                 const sulfur_triangled *triangles,
                                                 uint32_t triangle_count,
                                                 sulfur_ray_hitd *hits);

typedef struct sulfur_aabbf {
    sulfur_vec3f min;
    sulfur_vec3f max;
} sulfur_aabbf;

typedef struct sulfur_aabbd {
    sulfur_vec3d min;
    sulfur_vec3d max;
} sulfur_aabbd;

sulfur_status sulfur_aabb_transform_f64(sulfur_aabbd bounds, sulfur_mat4d transform, sulfur_aabbd *result);

typedef struct sulfur_mesh_bounds {
    sulfur_aabbf box;
    sulfur_vec3d center;
    sulfur_vec3d dimensions;
    double radius;
} sulfur_mesh_bounds;

sulfur_status sulfur_mesh_bounds_f32(const sulfur_vec3f *positions, uint32_t count,
                                      sulfur_mesh_bounds *bounds);

sulfur_status sulfur_geometry_planar_texcoords_f32(const sulfur_vec3f *positions, uint32_t vertex_count,
    const uint32_t *indices, uint32_t index_count, sulfur_vec2f *texcoords);

typedef enum sulfur_mesh_topology {
    SULFUR_MESH_TRIANGLES,
    SULFUR_MESH_LINES,
    SULFUR_MESH_POINTS,
} sulfur_mesh_topology;

typedef struct sulfur_geometry_section {
    sulfur_mesh_topology topology;
    uint32_t first_index;
    uint32_t index_count;
} sulfur_geometry_section;

typedef struct sulfur_geometry_view {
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
} sulfur_geometry_view;

typedef struct sulfur_geometry_vertices {
    sulfur_vec3f *positions;
    sulfur_vec3f *normals;
    sulfur_vec2f *texcoords;
    sulfur_vec4f *colors;
    sulfur_vec4f *tangents;
} sulfur_geometry_vertices;

typedef struct sulfur_coordinate_system sulfur_coordinate_system;

typedef struct sulfur_geometry_coordinate_map {
    const sulfur_coordinate_system *coordinates;
    const sulfur_vec3d *positions;
    const sulfur_vec3f *normals;
    const sulfur_vec4f *tangents;
    uint32_t vertex_count;
    const uint32_t *triangles;
    uint32_t index_count;
    sulfur_vec3d origin;
} sulfur_geometry_coordinate_map;

sulfur_status sulfur_geometry_map_coordinates(const sulfur_geometry_coordinate_map *source,
    sulfur_geometry_vertices output, uint32_t *triangles, sulfur_mesh_bounds *bounds);

typedef struct sulfur_surface_tangent_description {
    const sulfur_vec3f *positions, *normals;
    const sulfur_vec2f *texcoords;
    uint32_t vertex_count;
    const uint32_t *indices;
    uint32_t index_count;
    size_t max_temporary_bytes;
} sulfur_surface_tangent_description;

sulfur_status sulfur_surface_tangents_generate(const sulfur_surface_tangent_description *surface,
    sulfur_vec4f *corner_tangents);

typedef enum sulfur_primitive_surface {
    SULFUR_PRIMITIVE_SURFACE,
    SULFUR_PRIMITIVE_POSITIVE_X,
    SULFUR_PRIMITIVE_NEGATIVE_X,
    SULFUR_PRIMITIVE_POSITIVE_Y,
    SULFUR_PRIMITIVE_NEGATIVE_Y,
    SULFUR_PRIMITIVE_POSITIVE_Z,
    SULFUR_PRIMITIVE_NEGATIVE_Z,
    SULFUR_PRIMITIVE_FRONT,
    SULFUR_PRIMITIVE_BACK,
    SULFUR_PRIMITIVE_DISK,
    SULFUR_PRIMITIVE_SIDE,
    SULFUR_PRIMITIVE_TOP,
    SULFUR_PRIMITIVE_BOTTOM,
    SULFUR_PRIMITIVE_ELEVATION,
} sulfur_primitive_surface;

typedef struct sulfur_primitive_section {
#if defined(__cplusplus) && (defined(__GNUC__) || defined(__clang__))
    __extension__
#endif
    union {
        sulfur_geometry_section geometry;
        struct {
            sulfur_mesh_topology topology;
            uint32_t first_index;
            uint32_t index_count;
        };
    };
    sulfur_primitive_surface surface;
} sulfur_primitive_section;

typedef struct sulfur_primitive_mesh {
    sulfur_geometry_view geometry;
#if defined(__cplusplus) && (defined(__GNUC__) || defined(__clang__))
    __extension__
#endif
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
    sulfur_primitive_section *sections;
    uint32_t section_count;
    uint32_t *source_vertices, *source_cells, *position_ids;
} sulfur_primitive_mesh;

typedef struct sulfur_primitive_options {
    bool vertex_colors;
    sulfur_vec4f color;
    bool tangents;
    double azimuth_start;
    bool mirror_bottom_cap_v;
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

typedef struct sulfur_primitive_box_description {
    float width, height, depth;
    uint32_t x_segments, y_segments, z_segments;
    uint32_t faces;
} sulfur_primitive_box_description;

typedef enum sulfur_revolved_surfaces {
    SULFUR_REVOLVED_SIDE = 1U,
    SULFUR_REVOLVED_TOP = 2U,
    SULFUR_REVOLVED_BOTTOM = 4U,
    SULFUR_REVOLVED_ALL_SURFACES = 7U,
} sulfur_revolved_surfaces;

typedef struct sulfur_primitive_frustum_description {
    float bottom_radius, top_radius, height;
    uint32_t radial_segments, vertical_segments;
    uint32_t surfaces;
} sulfur_primitive_frustum_description;

typedef struct sulfur_primitive_plane_description {
    float width, height;
    uint32_t x_segments, y_segments;
    sulfur_vec3f normal, up;
    bool double_sided;
} sulfur_primitive_plane_description;

typedef struct sulfur_primitive_disk_description {
    float inner_radius, outer_radius;
    uint32_t radial_segments, angular_segments;
    double start_angle, end_angle;
} sulfur_primitive_disk_description;

sulfur_status sulfur_circle_arc_sample_f32(float radius, double start, double sweep,
    uint32_t segments, sulfur_vec2f *points);
sulfur_status sulfur_geometry_circle_arc_xy_f32(float radius, double start, double sweep, uint32_t segments,
    bool close_to_center, sulfur_vec3f *positions, sulfur_vec2f *texcoords, uint32_t capacity, uint32_t *count);
sulfur_status sulfur_geometry_planar_triangles_xy_f32(const sulfur_vec3f *positions, uint32_t count,
    sulfur_vec2f *texcoords, uint32_t *indices, uint32_t *index_count);

enum { SULFUR_NURBS_MAX_ORDER = 32 };

typedef struct sulfur_nurbs_axis {
    const double *knots;
    uint32_t count, order, knot_count;
} sulfur_nurbs_axis;

typedef struct sulfur_nurbs_curve {
    sulfur_nurbs_axis axis;
    const sulfur_vec3d *control_points;
    const double *weights;
    uint32_t weight_count;
} sulfur_nurbs_curve;

typedef struct sulfur_nurbs_surface {
    sulfur_nurbs_axis u, v;
    const sulfur_vec3d *control_points;
    const double *weights;
    uint32_t weight_count;
} sulfur_nurbs_surface;

typedef struct sulfur_nurbs_curve_result {
    sulfur_vec3d position, derivative;
} sulfur_nurbs_curve_result;

typedef struct sulfur_nurbs_surface_result {
    sulfur_vec3d position, du, dv, normal;
    bool normal_defined;
} sulfur_nurbs_surface_result;

typedef struct sulfur_nurbs_parameter {
    double value;
    bool break_before;
} sulfur_nurbs_parameter;

typedef struct sulfur_nurbs_limits {
    uint32_t max_samples, max_vertices, max_indices;
    uint64_t max_work;
    size_t max_working_bytes, max_retained_bytes;
    bool (*cancelled)(void *user);
    void *user;
} sulfur_nurbs_limits;

typedef struct sulfur_nurbs_tessellation {
    uint32_t u_subdivisions, v_subdivisions;
    const sulfur_nurbs_surface *texture;
    sulfur_vec3d origin;
    sulfur_nurbs_limits limits;
} sulfur_nurbs_tessellation;

sulfur_status sulfur_nurbs_knots_f64(uint32_t count, uint32_t order, bool clamped, double *knots);
sulfur_status sulfur_nurbs_axis_domain(const sulfur_nurbs_axis *axis, sulfur_vec2d *domain);
sulfur_status sulfur_nurbs_continuous_axis_domain(const sulfur_nurbs_axis *axis, sulfur_vec2d *domain);
bool sulfur_nurbs_grid_has_unit_weight_seam_f64(const double *points, const double *weights,
    uint32_t u_count, uint32_t v_count, uint32_t tuple_size, uint32_t order, bool along_v);
sulfur_status sulfur_nurbs_axis_sample(const sulfur_nurbs_axis *axis, uint32_t subdivisions,
    const sulfur_nurbs_limits *limits, sulfur_nurbs_parameter **samples, uint32_t *count);
sulfur_status sulfur_nurbs_curve_evaluate_f64(const sulfur_nurbs_curve *curve, double parameter,
    sulfur_nurbs_curve_result *result);
sulfur_status sulfur_nurbs_surface_evaluate_f64(const sulfur_nurbs_surface *surface, sulfur_vec2d parameter,
    sulfur_nurbs_surface_result *result);
sulfur_status sulfur_nurbs_curve_evaluate_many_f64(const sulfur_nurbs_curve *curve,
    const double *parameters, uint32_t count, const sulfur_nurbs_limits *limits, sulfur_nurbs_curve_result *results);
sulfur_status sulfur_nurbs_surface_evaluate_many_f64(const sulfur_nurbs_surface *surface,
    const sulfur_vec2d *parameters, uint32_t count, const sulfur_nurbs_limits *limits, sulfur_nurbs_surface_result *results);
bool sulfur_polyline_points_match_f64(sulfur_vec3d reference, sulfur_vec3d point, double tolerance);
sulfur_status sulfur_nurbs_curve_polyline_f64(const sulfur_nurbs_curve *curve, uint32_t subdivisions,
    double tolerance, const sulfur_nurbs_limits *limits, sulfur_vec3d **points, uint32_t *count);
sulfur_status sulfur_nurbs_curve_tessellate(const sulfur_nurbs_curve *curve, const sulfur_nurbs_tessellation *settings,
    sulfur_primitive_mesh **mesh);
sulfur_status sulfur_nurbs_surface_tessellate(const sulfur_nurbs_surface *surface, const sulfur_nurbs_tessellation *settings,
    sulfur_primitive_mesh **mesh);

typedef enum sulfur_nurbs_boundary {
    SULFUR_NURBS_MIN_U, SULFUR_NURBS_MAX_U, SULFUR_NURBS_MIN_V, SULFUR_NURBS_MAX_V,
} sulfur_nurbs_boundary;

bool sulfur_nurbs_boundaries_match(const sulfur_nurbs_surface *a, sulfur_nurbs_boundary a_edge,
    const sulfur_nurbs_surface *b, sulfur_nurbs_boundary b_edge);

typedef struct sulfur_nurbs_subdivision_plan sulfur_nurbs_subdivision_plan;
typedef struct sulfur_nurbs_patch_subdivisions {
    const sulfur_nurbs_surface *surface;
    uint32_t patch, u, v;
} sulfur_nurbs_patch_subdivisions;

sulfur_status sulfur_nurbs_subdivision_plan_create(uint32_t patch_count, sulfur_nurbs_subdivision_plan **plan);
void sulfur_nurbs_subdivision_plan_destroy(sulfur_nurbs_subdivision_plan *plan);
sulfur_status sulfur_nurbs_subdivision_plan_connect(sulfur_nurbs_subdivision_plan *plan,
    const sulfur_nurbs_patch_subdivisions *patches, uint32_t count, bool (*cancelled)(void *user), void *user);
sulfur_status sulfur_nurbs_subdivision_plan_get(sulfur_nurbs_subdivision_plan *plan, uint32_t patch,
    uint32_t subdivisions[2]);

typedef enum sulfur_elevation_diagonal {
    SULFUR_ELEVATION_DIAGONAL_FORWARD,
    SULFUR_ELEVATION_DIAGONAL_BACKWARD,
    SULFUR_ELEVATION_DIAGONAL_ALTERNATING,
} sulfur_elevation_diagonal;

typedef struct sulfur_elevation_frame {
    sulfur_vec3f origin, column, row, up;
} sulfur_elevation_frame;

typedef struct sulfur_primitive_elevation_description {
    const float *samples;
    size_t sample_count;
    const sulfur_vec4f *colors;
    size_t color_count;
    uint32_t columns, rows;
    float spacing_x, spacing_z;
    float height_scale;
    sulfur_elevation_diagonal diagonal;
    bool flat_normals;
    const sulfur_elevation_frame *frame;
    double crease_radians;
    size_t max_working_bytes;
    bool use_crease_angle, reverse_winding, retain_sources, topology_only;
} sulfur_primitive_elevation_description;

typedef struct sulfur_extrusion_profile {
    double frame_seconds, vertex_seconds, triangulation_seconds, normal_seconds;
    size_t working_bytes_bound, retained_bytes;
} sulfur_extrusion_profile;

typedef struct sulfur_primitive_extrusion_description {
    const sulfur_vec2d *cross_section;
    const sulfur_vec3d *spine;
    const sulfur_vec2d *scales;
    const sulfur_vec4d *orientations;
    uint32_t cross_section_count, spine_count, scale_count, orientation_count;
    sulfur_vec3d origin;
    double crease_radians;
    uint32_t max_indices, max_profile_points;
    size_t max_working_bytes, max_retained_bytes;
    bool closed_profile, closed_spine, begin_cap, end_cap, reverse_winding, retain_sources;
    sulfur_extrusion_profile *profile;
} sulfur_primitive_extrusion_description;

typedef enum sulfur_extrusion_failure {
    SULFUR_EXTRUSION_VALID,
    SULFUR_EXTRUSION_ARGUMENT,
    SULFUR_EXTRUSION_CROSS_SECTION,
    SULFUR_EXTRUSION_SPINE,
    SULFUR_EXTRUSION_SCALE,
    SULFUR_EXTRUSION_ORIENTATION,
    SULFUR_EXTRUSION_FRAME,
    SULFUR_EXTRUSION_SIDE,
    SULFUR_EXTRUSION_BEGIN_CAP,
    SULFUR_EXTRUSION_END_CAP,
    SULFUR_EXTRUSION_NORMALS,
    SULFUR_EXTRUSION_PRECISION,
    SULFUR_EXTRUSION_LIMIT,
    SULFUR_EXTRUSION_ALLOCATION,
    SULFUR_EXTRUSION_CANCELLED,
} sulfur_extrusion_failure;

typedef struct sulfur_extrusion_options {
    uint64_t max_polygon_work;
    bool (*cancelled)(void *user);
    void *cancel_user;
    bool split_touching_caps, omit_invalid_caps;
} sulfur_extrusion_options;

typedef struct sulfur_extrusion_result {
    sulfur_extrusion_failure failure;
    uint32_t spine_point, profile_corner;
    sulfur_polygon_failure polygon_failure, cap_failure[2];
    uint64_t polygon_work;
    uint32_t split_side_cells;
    unsigned split_caps, omitted_caps;
    bool empty;
} sulfur_extrusion_result;

sulfur_status sulfur_primitive_box(const sulfur_primitive_box_description *desc,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh);
sulfur_status sulfur_primitive_sphere(float radius, uint32_t longitude, uint32_t latitude,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh);
sulfur_status sulfur_primitive_ellipsoid(sulfur_vec3f radii, uint32_t longitude, uint32_t latitude,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh);
sulfur_status sulfur_primitive_cylinder(float radius, float height, uint32_t radial_segments,
    uint32_t vertical_segments, uint32_t surfaces, const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh);
sulfur_status sulfur_primitive_cone(float radius, float height, uint32_t radial_segments,
    uint32_t vertical_segments, uint32_t surfaces, const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh);
sulfur_status sulfur_primitive_frustum(const sulfur_primitive_frustum_description *desc,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh);
sulfur_status sulfur_primitive_plane(const sulfur_primitive_plane_description *desc,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh);
sulfur_status sulfur_primitive_disk(const sulfur_primitive_disk_description *desc,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh);
sulfur_status sulfur_primitive_disk_xy(const sulfur_primitive_disk_description *desc,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh);
sulfur_status sulfur_primitive_torus(float major_radius, float minor_radius, uint32_t major_segments,
    uint32_t minor_segments, const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh);
sulfur_status sulfur_primitive_capsule(float radius, float cylinder_height, uint32_t radial_segments,
    uint32_t hemisphere_segments, const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh);
sulfur_status sulfur_primitive_elevation_grid(const sulfur_primitive_elevation_description *desc,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh);
sulfur_status sulfur_primitive_extrusion(const sulfur_primitive_extrusion_description *desc,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh);
sulfur_status sulfur_primitive_extrusion_ex(const sulfur_primitive_extrusion_description *desc,
    const sulfur_primitive_options *options, const sulfur_extrusion_options *extrusion_options,
    sulfur_primitive_mesh **mesh, sulfur_extrusion_result *result);
sulfur_status sulfur_primitive_mesh_update_bounds(sulfur_primitive_mesh *mesh);
void sulfur_primitive_mesh_destroy(sulfur_primitive_mesh *mesh);

typedef sulfur_vec3d (*sulfur_convex_support_f64)(const void *shape, sulfur_vec3d direction);

typedef struct sulfur_convex_proximity_f64 {
    sulfur_vec3d point_a, point_b, normal;
    double separation;
} sulfur_convex_proximity_f64;

sulfur_status sulfur_convex_proximity_query_f64(sulfur_convex_support_f64 support_a, const void *a,
    sulfur_convex_support_f64 support_b, const void *b, unsigned dimensions, sulfur_vec3d initial_axis,
    double tolerance, sulfur_convex_proximity_f64 *result);

typedef struct sulfur_collision_pair {
    uint32_t a;
    uint32_t b;
} sulfur_collision_pair;

sulfur_status sulfur_aabb_detect_collisions_f32(sulfur_math_context *context,
                                                const sulfur_aabbf *boxes, uint32_t box_count,
                                                sulfur_collision_pair *pairs,
                                                uint64_t pair_capacity,
                                                uint64_t *pair_count_out);
sulfur_status sulfur_aabb_detect_collisions_f64(sulfur_math_context *context,
                                                const sulfur_aabbd *boxes, uint32_t box_count,
                                                sulfur_collision_pair *pairs,
                                                uint64_t pair_capacity,
                                                uint64_t *pair_count_out);

typedef enum sulfur_sdf_primitive_type {
    SULFUR_SDF_SPHERE = 0,
    SULFUR_SDF_BOX = 1,
    SULFUR_SDF_CAPSULE = 2,
} sulfur_sdf_primitive_type;

typedef struct sulfur_sdf_primitivef {
    uint32_t type;
    float radius;
    sulfur_vec3f p0;
    sulfur_vec3f p1;
} sulfur_sdf_primitivef;

typedef struct sulfur_sdf_primitived {
    uint32_t type;
    double radius;
    sulfur_vec3d p0;
    sulfur_vec3d p1;
} sulfur_sdf_primitived;

float sulfur_sdf_eval_point_f32(sulfur_vec3f point,
                                const sulfur_sdf_primitivef *primitives,
                                uint32_t primitive_count);
double sulfur_sdf_eval_point_f64(sulfur_vec3d point,
                                 const sulfur_sdf_primitived *primitives,
                                 uint32_t primitive_count);

sulfur_status sulfur_sdf_grid_f32(sulfur_math_context *context,
                                  const sulfur_sdf_primitivef *primitives,
                                  uint32_t primitive_count,
                                  sulfur_vec3f origin, sulfur_vec3f spacing,
                                  uint32_t nx, uint32_t ny, uint32_t nz,
                                  float *out);
sulfur_status sulfur_sdf_grid_f64(sulfur_math_context *context,
                                  const sulfur_sdf_primitived *primitives,
                                  uint32_t primitive_count,
                                  sulfur_vec3d origin, sulfur_vec3d spacing,
                                  uint32_t nx, uint32_t ny, uint32_t nz,
                                  double *out);

typedef enum sulfur_line_cap {
    SULFUR_LINE_CAP_BUTT = 0,
    SULFUR_LINE_CAP_ROUND = 1,
    SULFUR_LINE_CAP_SQUARE = 2,
} sulfur_line_cap;

typedef enum sulfur_line_join {
    SULFUR_LINE_JOIN_MITER = 0,
    SULFUR_LINE_JOIN_ROUND = 1,
    SULFUR_LINE_JOIN_BEVEL = 2,
} sulfur_line_join;

typedef struct sulfur_stroke_style_f64 {
    double width;
    double miter_limit;
    sulfur_line_cap cap;
    sulfur_line_join join;
    const double *dash_array;
    size_t dash_count;
    double dash_offset;
    double tolerance;
} sulfur_stroke_style_f64;

typedef struct sulfur_contour_f64 {
    sulfur_vec2d *points;
    size_t count;
    bool closed;
} sulfur_contour_f64;

sulfur_status sulfur_contour_append_planar_f64(sulfur_contour_f64 *contour, const sulfur_vec3d *points,
    size_t count, size_t max_points, double tolerance);
bool sulfur_contour_close_f64(sulfur_contour_f64 *contour, double tolerance);

sulfur_status sulfur_nurbs_trimmed_surface_tessellate(const sulfur_nurbs_surface *surface,
    const sulfur_nurbs_tessellation *settings, const sulfur_contour_f64 *contours, size_t contour_count,
    sulfur_primitive_mesh **mesh);

sulfur_status sulfur_arc_to_cubics_f64(sulfur_vec2d start, double rx, double ry,
                                       double x_axis_rotation_deg,
                                       bool large_arc, bool sweep,
                                       sulfur_vec2d end,
                                       sulfur_vec2d cubics_out[12],
                                       size_t *segment_count_out);
void sulfur_bezier_quadratic_bounds_f64(sulfur_vec2d p0, sulfur_vec2d p1,
                                        sulfur_vec2d p2, sulfur_vec2d *min_out,
                                        sulfur_vec2d *max_out);
void sulfur_bezier_cubic_bounds_f64(sulfur_vec2d p0, sulfur_vec2d p1,
                                    sulfur_vec2d p2, sulfur_vec2d p3,
                                    sulfur_vec2d *min_out,
                                    sulfur_vec2d *max_out);
sulfur_status sulfur_bezier_quadratic_flatten_f64(
    sulfur_vec2d p0, sulfur_vec2d p1, sulfur_vec2d p2,
    const double transform_2x3[6], double tolerance,
    sulfur_vec2d **points, size_t *count, size_t *capacity, size_t max_points);
sulfur_status sulfur_bezier_cubic_flatten_f64(
    sulfur_vec2d p0, sulfur_vec2d p1, sulfur_vec2d p2, sulfur_vec2d p3,
    const double transform_2x3[6], double tolerance,
    sulfur_vec2d **points, size_t *count, size_t *capacity, size_t max_points);
sulfur_status sulfur_stroke_expand_contours_f64(
    const sulfur_contour_f64 *input_contours, size_t input_count,
    const sulfur_stroke_style_f64 *style, sulfur_contour_f64 **out_contours,
    size_t *out_count, size_t max_points);
void sulfur_contours_free_f64(sulfur_contour_f64 *contours, size_t count);
sulfur_status sulfur_contours_triangulate_f64(const sulfur_contour_f64 *contours, size_t count,
    size_t max_vertices, sulfur_vec2f **vertices, size_t *vertex_count);
bool sulfur_point_in_contours_f64(sulfur_vec2d point,
                                  const sulfur_contour_f64 *contours,
                                  size_t contour_count, bool even_odd);

enum { SULFUR_GEOMETRY_CLIP_MAX_VERTICES = 9 };
typedef struct sulfur_clip_vertex {
    sulfur_vec4d position;
    sulfur_vec3d barycentric;
} sulfur_clip_vertex;
sulfur_status sulfur_geometry_clip_triangle_volume(const sulfur_vec4d triangle[3],
    sulfur_clip_vertex polygon[SULFUR_GEOMETRY_CLIP_MAX_VERTICES], uint32_t *count);

#ifdef __cplusplus
}
#endif

#endif
