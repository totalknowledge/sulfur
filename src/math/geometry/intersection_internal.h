#ifndef SULFUR_MATH_INTERSECTION_INTERNAL_H
#define SULFUR_MATH_INTERSECTION_INTERNAL_H

#include <sulfur/math/geometry.h>

typedef struct sphere_native_ctx {
    const void *rays;
    const void *spheres;
    void *hits;
    uint32_t sphere_count;
    bool wide;
} sphere_native_ctx;

void sulfur_ray_triangles_native(bool fp64, const void *rays, uint64_t ray_count,
    const void *triangles, uint32_t triangle_count, void *hits);
void sulfur_ray_spheres_native_slice(void *user, uint64_t begin, uint64_t end, uint32_t worker_idx);

#endif
