#ifndef SULFUR_MATH_GEOMETRY_H
#define SULFUR_MATH_GEOMETRY_H

#include <sulfur/math.h>
#include <sulfur/math/vector.h>

#ifdef __cplusplus
extern "C" {
#endif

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

typedef struct sulfur_triangled {
    sulfur_vec3d v0;
    sulfur_vec3d v1;
    sulfur_vec3d v2;
} sulfur_triangled;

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

#ifdef __cplusplus
}
#endif

#endif
