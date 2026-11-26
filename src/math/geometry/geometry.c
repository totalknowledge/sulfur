#include "math/math_internal.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>

#include "src/math/geometry/ray_triangle_fp32.inc"
#include "src/math/geometry/ray_triangle_fp64.inc"

typedef struct ray_gpu_f32 {
    float origin[4];
    float direction[4];
} ray_gpu_f32;

typedef struct ray_gpu_f64 {
    double origin[4];
    double direction[4];
} ray_gpu_f64;

typedef struct tri_gpu_f32 {
    float v0[4];
    float e1[4];
    float e2[4];
} tri_gpu_f32;

typedef struct tri_gpu_f64 {
    double v0[4];
    double e1[4];
    double e2[4];
} tri_gpu_f64;

typedef struct hit_gpu_f32 {
    float t;
    float u;
    float v;
    float pad;
    uint32_t hit_count;
    uint32_t closest_triangle;
    uint32_t pad2;
    uint32_t pad3;
} hit_gpu_f32;

typedef struct hit_gpu_f64 {
    double t;
    double u;
    double v;
    double pad;
    uint32_t hit_count;
    uint32_t closest_triangle;
    uint32_t pad2;
    uint32_t pad3;
} hit_gpu_f64;

typedef struct ray_tri_push {
    uint32_t ray_count;
    uint32_t tri_count;
    uint32_t pad0;
    uint32_t pad1;
} ray_tri_push;

static sulfur_status ray_tri_partition(void *user, uint64_t first, uint32_t count,
                                       void *push, uint32_t size, uint32_t workgroups[3])
{
    const uint32_t *tri_count = user;
    (void)first;
    if (size != sizeof(ray_tri_push)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    ray_tri_push *p = push;
    p->ray_count = count;
    p->tri_count = *tri_count;
    p->pad0 = 0U;
    p->pad1 = 0U;
    workgroups[0] = (count - 1U) / 128U + 1U;
    workgroups[1] = 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_ray_intersect_triangle_f32(sulfur_rayf ray, sulfur_trianglef tri,
                                       float *t_out, float *u_out, float *v_out)
{
    const float eps = 1.0e-6f;
    const sulfur_vec3f e1 = sulfur_vec3f_sub(tri.v1, tri.v0);
    const sulfur_vec3f e2 = sulfur_vec3f_sub(tri.v2, tri.v0);
    const sulfur_vec3f h = sulfur_vec3f_cross(ray.direction, e2);
    const float a = sulfur_vec3f_dot(e1, h);
    if (fabsf(a) <= eps) {
        return false;
    }
    const float f = 1.0f / a;
    const sulfur_vec3f s = sulfur_vec3f_sub(ray.origin, tri.v0);
    const float u = f * sulfur_vec3f_dot(s, h);
    if (u < 0.0f || u > 1.0f) {
        return false;
    }
    const sulfur_vec3f q = sulfur_vec3f_cross(s, e1);
    const float v = f * sulfur_vec3f_dot(ray.direction, q);
    if (v < 0.0f || u + v > 1.0f) {
        return false;
    }
    const float t = f * sulfur_vec3f_dot(e2, q);
    if (t <= eps) {
        return false;
    }
    if (t_out != NULL) {
        *t_out = t;
    }
    if (u_out != NULL) {
        *u_out = u;
    }
    if (v_out != NULL) {
        *v_out = v;
    }
    return true;
}

bool sulfur_ray_intersect_triangle_f64(sulfur_rayd ray, sulfur_triangled tri,
                                       double *t_out, double *u_out, double *v_out)
{
    const double eps = 1.0e-12;
    const sulfur_vec3d e1 = sulfur_vec3d_sub(tri.v1, tri.v0);
    const sulfur_vec3d e2 = sulfur_vec3d_sub(tri.v2, tri.v0);
    const sulfur_vec3d h = sulfur_vec3d_cross(ray.direction, e2);
    const double a = sulfur_vec3d_dot(e1, h);
    if (fabs(a) <= eps) {
        return false;
    }
    const double f = 1.0 / a;
    const sulfur_vec3d s = sulfur_vec3d_sub(ray.origin, tri.v0);
    const double u = f * sulfur_vec3d_dot(s, h);
    if (u < 0.0 || u > 1.0) {
        return false;
    }
    const sulfur_vec3d q = sulfur_vec3d_cross(s, e1);
    const double v = f * sulfur_vec3d_dot(ray.direction, q);
    if (v < 0.0 || u + v > 1.0) {
        return false;
    }
    const double t = f * sulfur_vec3d_dot(e2, q);
    if (t <= eps) {
        return false;
    }
    if (t_out != NULL) {
        *t_out = t;
    }
    if (u_out != NULL) {
        *u_out = u;
    }
    if (v_out != NULL) {
        *v_out = v;
    }
    return true;
}

static sulfur_status ray_intersect_batch(sulfur_math_context *context, bool fp64,
                                         const void *rays, uint64_t ray_count,
                                         const void *triangles, uint32_t triangle_count,
                                         void *hits)
{
    if (rays == NULL || triangles == NULL || hits == NULL ||
        ray_count == 0U || triangle_count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t ray_gpu_sz = fp64 ? sizeof(ray_gpu_f64) : sizeof(ray_gpu_f32);
    const uint64_t tri_gpu_sz = fp64 ? sizeof(tri_gpu_f64) : sizeof(tri_gpu_f32);
    const uint64_t hit_gpu_sz = fp64 ? sizeof(hit_gpu_f64) : sizeof(hit_gpu_f32);
    uint64_t ray_bytes = 0U;
    uint64_t tri_bytes = 0U;
    uint64_t hit_bytes = 0U;
    if (!sulfur_math_mul_u64(ray_count, ray_gpu_sz, &ray_bytes) ||
        !sulfur_math_mul_u64(triangle_count, tri_gpu_sz, &tri_bytes) ||
        !sulfur_math_mul_u64(ray_count, hit_gpu_sz, &hit_bytes) ||
        ray_bytes > SIZE_MAX || tri_bytes > SIZE_MAX || hit_bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const double work_ops = (double)ray_count * (double)triangle_count * 25.0;
    const uint64_t xfer = ray_bytes + tri_bytes + hit_bytes;

    if (sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_GEOMETRY, fp64, work_ops, xfer)) {
        const sulfur_compute_binding_desc descs[3] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const uint64_t elem = fp64 ? sizeof(double) : sizeof(float);
        const sulfur_compute_program_desc prog_desc = {
            .spirv = fp64 ? (const void *)sulfur_math_ray_triangle_fp64_spirv :
                            (const void *)sulfur_math_ray_triangle_fp32_spirv,
            .spirv_size = fp64 ? sizeof(sulfur_math_ray_triangle_fp64_spirv) :
                                 sizeof(sulfur_math_ray_triangle_fp32_spirv),
            .entry_point = "main",
            .bindings = descs,
            .binding_count = 3U,
            .push_constant_size = sizeof(ray_tri_push),
            .local_size = {128U, 1U, 1U},
            .shared_memory_bytes = (uint32_t)(64U * 3U * 4U * elem),
            .required_features = {.float_64 = fp64},
        };
        sulfur_compute_program *program = NULL;
        const sulfur_math_program_id id = fp64 ? SULFUR_MATH_PROG_RAY_TRI_F64 :
                                                 SULFUR_MATH_PROG_RAY_TRI_F32;
        if (sulfur_math_get_program(context, id, &prog_desc, &program) == SULFUR_STATUS_SUCCESS) {
            void *gpu_rays = malloc((size_t)ray_bytes);
            void *gpu_tris = malloc((size_t)tri_bytes);
            void *gpu_hits = malloc((size_t)hit_bytes);
            if (gpu_rays == NULL || gpu_tris == NULL || gpu_hits == NULL) {
                free(gpu_rays);
                free(gpu_tris);
                free(gpu_hits);
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            if (fp64) {
                const sulfur_rayd *r = rays;
                const sulfur_triangled *t = triangles;
                ray_gpu_f64 *gr = gpu_rays;
                tri_gpu_f64 *gt = gpu_tris;
                for (uint64_t i = 0U; i < ray_count; ++i) {
                    gr[i] = (ray_gpu_f64){
                        .origin = {r[i].origin.x, r[i].origin.y, r[i].origin.z, 0.0},
                        .direction = {r[i].direction.x, r[i].direction.y, r[i].direction.z, 0.0},
                    };
                }
                for (uint32_t i = 0U; i < triangle_count; ++i) {
                    const sulfur_vec3d e1 = sulfur_vec3d_sub(t[i].v1, t[i].v0);
                    const sulfur_vec3d e2 = sulfur_vec3d_sub(t[i].v2, t[i].v0);
                    gt[i] = (tri_gpu_f64){
                        .v0 = {t[i].v0.x, t[i].v0.y, t[i].v0.z, 0.0},
                        .e1 = {e1.x, e1.y, e1.z, 0.0},
                        .e2 = {e2.x, e2.y, e2.z, 0.0},
                    };
                }
            } else {
                const sulfur_rayf *r = rays;
                const sulfur_trianglef *t = triangles;
                ray_gpu_f32 *gr = gpu_rays;
                tri_gpu_f32 *gt = gpu_tris;
                for (uint64_t i = 0U; i < ray_count; ++i) {
                    gr[i] = (ray_gpu_f32){
                        .origin = {r[i].origin.x, r[i].origin.y, r[i].origin.z, 0.0f},
                        .direction = {r[i].direction.x, r[i].direction.y, r[i].direction.z, 0.0f},
                    };
                }
                for (uint32_t i = 0U; i < triangle_count; ++i) {
                    const sulfur_vec3f e1 = sulfur_vec3f_sub(t[i].v1, t[i].v0);
                    const sulfur_vec3f e2 = sulfur_vec3f_sub(t[i].v2, t[i].v0);
                    gt[i] = (tri_gpu_f32){
                        .v0 = {t[i].v0.x, t[i].v0.y, t[i].v0.z, 0.0f},
                        .e1 = {e1.x, e1.y, e1.z, 0.0f},
                        .e2 = {e2.x, e2.y, e2.z, 0.0f},
                    };
                }
            }
            const sulfur_scheduler_binding bindings[3] = {
                {.binding = 0U, .input = gpu_rays, .bytes_per_element = ray_gpu_sz},
                {.binding = 1U, .input = gpu_tris, .shared_bytes = tri_bytes},
                {.binding = 2U, .output = gpu_hits, .bytes_per_element = hit_gpu_sz},
            };
            uint32_t tri_arg = triangle_count;
            const sulfur_scheduler_workload workload = {
                .program = program,
                .element_count = ray_count,
                .bindings = bindings,
                .binding_count = 3U,
                .partition = ray_tri_partition,
                .user = &tri_arg,
                .profile_key = ((uint64_t)fp64 << 48U) ^ (800ULL << 32U) ^ triangle_count,
            };
            const sulfur_status sched = sulfur_math_execute_scheduled(
                context, SULFUR_MATH_CLASS_GEOMETRY, fp64, work_ops, xfer, &workload);
            if (sched == SULFUR_STATUS_SUCCESS) {
                if (fp64) {
                    sulfur_ray_hitd *out = hits;
                    const hit_gpu_f64 *gh = gpu_hits;
                    for (uint64_t i = 0U; i < ray_count; ++i) {
                        out[i] = (sulfur_ray_hitd){
                            .t = gh[i].t,
                            .u = gh[i].u,
                            .v = gh[i].v,
                            .hit_count = gh[i].hit_count,
                            .closest_triangle = gh[i].closest_triangle,
                        };
                    }
                } else {
                    sulfur_ray_hitf *out = hits;
                    const hit_gpu_f32 *gh = gpu_hits;
                    for (uint64_t i = 0U; i < ray_count; ++i) {
                        out[i] = (sulfur_ray_hitf){
                            .t = gh[i].t,
                            .u = gh[i].u,
                            .v = gh[i].v,
                            .hit_count = gh[i].hit_count,
                            .closest_triangle = gh[i].closest_triangle,
                        };
                    }
                }
                free(gpu_rays);
                free(gpu_tris);
                free(gpu_hits);
                return SULFUR_STATUS_SUCCESS;
            }
            free(gpu_rays);
            free(gpu_tris);
            free(gpu_hits);
            if (sched != SULFUR_STATUS_UNSUPPORTED) {
                return sched;
            }
        }
    }

    const double started = sulfur_math_now();
    if (fp64) {
        const sulfur_rayd *r = rays;
        const sulfur_triangled *t = triangles;
        sulfur_ray_hitd *out = hits;
        for (uint64_t i = 0U; i < ray_count; ++i) {
            double best_t = HUGE_VAL;
            double best_u = 0.0;
            double best_v = 0.0;
            uint32_t count = 0U;
            uint32_t closest = UINT32_MAX;
            for (uint32_t j = 0U; j < triangle_count; ++j) {
                double ht = 0.0;
                double hu = 0.0;
                double hv = 0.0;
                if (sulfur_ray_intersect_triangle_f64(r[i], t[j], &ht, &hu, &hv)) {
                    ++count;
                    if (ht < best_t) {
                        best_t = ht;
                        best_u = hu;
                        best_v = hv;
                        closest = j;
                    }
                }
            }
            out[i] = (sulfur_ray_hitd){
                .t = count > 0U ? best_t : 0.0,
                .u = best_u,
                .v = best_v,
                .hit_count = count,
                .closest_triangle = closest,
            };
        }
    } else {
        const sulfur_rayf *r = rays;
        const sulfur_trianglef *t = triangles;
        sulfur_ray_hitf *out = hits;
        for (uint64_t i = 0U; i < ray_count; ++i) {
            float best_t = HUGE_VALF;
            float best_u = 0.0f;
            float best_v = 0.0f;
            uint32_t count = 0U;
            uint32_t closest = UINT32_MAX;
            for (uint32_t j = 0U; j < triangle_count; ++j) {
                float ht = 0.0f;
                float hu = 0.0f;
                float hv = 0.0f;
                if (sulfur_ray_intersect_triangle_f32(r[i], t[j], &ht, &hu, &hv)) {
                    ++count;
                    if (ht < best_t) {
                        best_t = ht;
                        best_u = hu;
                        best_v = hv;
                        closest = j;
                    }
                }
            }
            out[i] = (sulfur_ray_hitf){
                .t = count > 0U ? best_t : 0.0f,
                .u = best_u,
                .v = best_v,
                .hit_count = count,
                .closest_triangle = closest,
            };
        }
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_GEOMETRY, fp64,
                              work_ops, xfer, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ray_intersect_triangles_f32(sulfur_math_context *context,
                                                 const sulfur_rayf *rays, uint64_t ray_count,
                                                 const sulfur_trianglef *triangles,
                                                 uint32_t triangle_count,
                                                 sulfur_ray_hitf *hits)
{
    return ray_intersect_batch(context, false, rays, ray_count, triangles, triangle_count, hits);
}

sulfur_status sulfur_ray_intersect_triangles_f64(sulfur_math_context *context,
                                                 const sulfur_rayd *rays, uint64_t ray_count,
                                                 const sulfur_triangled *triangles,
                                                 uint32_t triangle_count,
                                                 sulfur_ray_hitd *hits)
{
    return ray_intersect_batch(context, true, rays, ray_count, triangles, triangle_count, hits);
}
