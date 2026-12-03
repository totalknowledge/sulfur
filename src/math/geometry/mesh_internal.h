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
sulfur_polygon_failure polygon_validate_ring(const double *positions, const uint32_t *ring,
    uint32_t count, long double *area, polygon_work_meter *meter);
uint32_t polygon_ear_clip(const double *positions, uint32_t *ring, uint32_t ring_count, uint32_t *result,
    polygon_work_meter *meter);
#include <math.h>

enum { POSITION, NORMAL, TEXCOORD, COLOR, TANGENT, ATTRIBUTE_COUNT };
extern const size_t sulfur_geometry_attribute_widths[ATTRIBUTE_COUNT];

sulfur_status sulfur_geometry_allocate_array(size_t count, size_t width, size_t limit, size_t *allocated,
                                             void **output);
sulfur_status sulfur_geometry_allocate_vertices(uint32_t count, unsigned mask, size_t limit, size_t *allocated,
                                                sulfur_geometry_vertices *vertices);
void sulfur_geometry_free_vertices(sulfur_geometry_vertices vertices);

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
