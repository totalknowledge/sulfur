#ifndef SULFUR_MATH_GEOMETRY_MESH_INTERNAL_H
#define SULFUR_MATH_GEOMETRY_MESH_INTERNAL_H

#include <sulfur/math/geometry.h>

typedef struct polygon_work_meter {
    const sulfur_polygon_options *options;
    sulfur_polygon_result *result;
} polygon_work_meter;

bool polygon_charge(polygon_work_meter *meter, uint64_t units);
long double polygon_turn(const double *positions, uint32_t first, uint32_t second, uint32_t third);
bool polygon_edges_intersect(const double *positions, uint32_t a, uint32_t b, uint32_t c, uint32_t d);
bool polygon_spatial_edges_intersect(sulfur_vec3d a, sulfur_vec3d b, sulfur_vec3d c, sulfur_vec3d d,
    double *parameters);
bool polygon_convex_quad(const sulfur_vec3d points[4], uint32_t indices[6]);
sulfur_polygon_failure polygon_validate_ring(const double *positions, const uint32_t *ring,
    uint32_t count, long double *area, polygon_work_meter *meter);
uint32_t polygon_ear_clip(const double *positions, uint32_t *ring, uint32_t ring_count, uint32_t *result,
    polygon_work_meter *meter);
sulfur_polygon_failure polygon_triangulate_touching_rings(const double *positions, uint32_t count,
    uint32_t *ring, uint32_t *indices, polygon_work_meter *meter);
#include <math.h>

enum { POSITION, NORMAL, TEXCOORD, COLOR, TANGENT, ATTRIBUTE_COUNT };
extern const size_t sulfur_geometry_attribute_widths[ATTRIBUTE_COUNT];

sulfur_status sulfur_geometry_allocate_array(size_t count, size_t width, size_t limit, size_t *allocated,
                                             void **output);
sulfur_status sulfur_geometry_allocate_vertices(uint32_t count, unsigned mask, size_t limit, size_t *allocated,
                                                sulfur_geometry_vertices *vertices);
void sulfur_geometry_free_vertices(sulfur_geometry_vertices vertices);

struct primitive_size {
    uint64_t vertices, indices;
    uint32_t sections;
};

sulfur_status allocate_primitive(struct primitive_size size, const sulfur_primitive_options *options,
    sulfur_primitive_mesh **out);
void primitive_vertex(sulfur_primitive_mesh *mesh, sulfur_vec3f position, sulfur_vec3f normal, sulfur_vec2f uv);
void primitive_triangle(sulfur_primitive_mesh *mesh, uint32_t a, uint32_t b, uint32_t c, bool reverse);
void primitive_section(sulfur_primitive_mesh *mesh, uint32_t first, sulfur_primitive_surface surface);
sulfur_status finish_primitive(sulfur_primitive_mesh **mesh);

struct extrusion_frame {
    uint32_t source;
    sulfur_vec3d y, z;
};

static inline bool same_extrusion_point(sulfur_vec3d a, sulfur_vec3d b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

static inline bool finite_extrusion_point(sulfur_vec3d point)
{
    return isfinite(point.x) && isfinite(point.y) && isfinite(point.z);
}

sulfur_status extrusion_frames(const sulfur_primitive_extrusion_description *desc, struct extrusion_frame *frames,
    uint32_t *ring_frame, uint32_t *frame_count);
sulfur_status extrusion_ring(const sulfur_primitive_extrusion_description *desc, const struct extrusion_frame *frame,
    uint32_t spine_index, uint32_t profile_count, uint32_t stride, const double *u, float v,
    sulfur_primitive_mesh *surface, sulfur_vec3d *precise);
uint32_t extrusion_cell(const sulfur_vec3d points[4], uint32_t indices[6], polygon_work_meter *meter);
bool extrusion_split_crossing(sulfur_primitive_mesh *surface, sulfur_vec3d *points, uint32_t corners[6],
    uint32_t indices[6], uint32_t *position_ids, uint32_t *source, polygon_work_meter *meter);
sulfur_status extrusion_cap(const sulfur_vec2d *profile, uint32_t count,
    bool split_touching, uint32_t *indices, polygon_work_meter *meter, bool *split);

static inline uint32_t surface_root(uint32_t *parents, uint32_t index)
{
    while (parents[index] != index) {
        parents[index] = parents[parents[index]];
        index = parents[index];
    }
    return index;
}

static inline void join_surface(uint32_t *parents, uint32_t a, uint32_t b)
{
    a = surface_root(parents, a);
    b = surface_root(parents, b);
    if (a != b) {
        parents[a < b ? b : a] = a < b ? a : b;
    }
}

static inline sulfur_vec3d surface_edge(sulfur_vec3f from, sulfur_vec3f to)
{
    return (sulfur_vec3d){(double)to.x - from.x, (double)to.y - from.y, (double)to.z - from.z};
}

static inline bool finite_position(sulfur_vec3f point)
{
    return isfinite(point.x) && isfinite(point.y) && isfinite(point.z);
}

#endif
