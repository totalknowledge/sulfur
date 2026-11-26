#include "math/math_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "src/math/geometry/ray_sphere_fp32.inc"
#include "src/math/geometry/ray_sphere_fp64.inc"

typedef struct sphere_ray_f32 {
    float origin[4];
    float direction[4];
} sphere_ray_f32;

typedef struct sphere_ray_f64 {
    double origin[4];
    double direction[4];
} sphere_ray_f64;

typedef struct sphere_hit_f32 {
    float t;
    uint32_t count;
    uint32_t sphere;
} sphere_hit_f32;

typedef struct sphere_hit_f64 {
    double t;
    uint32_t count;
    uint32_t sphere;
} sphere_hit_f64;

typedef struct sphere_state {
    uint32_t count;
} sphere_state;

static bool sphere_intersection(double ox, double oy, double oz,
                                double dx, double dy, double dz,
                                double cx, double cy, double cz, double radius,
                                double *distance)
{
    if (!isfinite(ox) || !isfinite(oy) || !isfinite(oz) ||
        !isfinite(dx) || !isfinite(dy) || !isfinite(dz) ||
        !isfinite(cx) || !isfinite(cy) || !isfinite(cz) ||
        !isfinite(radius) || radius <= 0.0) {
        return false;
    }
    const double rx = ox - cx;
    const double ry = oy - cy;
    const double rz = oz - cz;
    const double a = dx * dx + dy * dy + dz * dz;
    if (!(a > 0.0)) {
        return false;
    }
    const double half_b = rx * dx + ry * dy + rz * dz;
    const double c = rx * rx + ry * ry + rz * rz - radius * radius;
    const double discriminant = half_b * half_b - a * c;
    if (!(discriminant >= 0.0)) {
        return false;
    }
    const double root = sqrt(discriminant);
    double t = (-half_b - root) / a;
    if (t < 0.0) {
        t = (-half_b + root) / a;
    }
    if (!(t >= 0.0) || !isfinite(t)) {
        return false;
    }
    if (distance != NULL) {
        *distance = t;
    }
    return true;
}

bool sulfur_ray_intersect_sphere_f32(sulfur_rayf ray, sulfur_spheref sphere, float *t_out)
{
    double distance = 0.0;
    const bool hit = sphere_intersection(ray.origin.x, ray.origin.y, ray.origin.z,
                                         ray.direction.x, ray.direction.y, ray.direction.z,
                                         sphere.center.x, sphere.center.y, sphere.center.z,
                                         sphere.radius, &distance);
    if (hit && t_out != NULL) {
        *t_out = (float)distance;
    }
    return hit;
}

bool sulfur_ray_intersect_sphere_f64(sulfur_rayd ray, sulfur_sphered sphere, double *t_out)
{
    return sphere_intersection(ray.origin.x, ray.origin.y, ray.origin.z,
                               ray.direction.x, ray.direction.y, ray.direction.z,
                               sphere.center.x, sphere.center.y, sphere.center.z,
                               sphere.radius, t_out);
}

static sulfur_status sphere_partition(void *user, uint64_t first, uint32_t count,
                                      void *push, uint32_t size, uint32_t workgroups[3])
{
    (void)first;
    if (user == NULL || push == NULL || size != 2U * sizeof(uint32_t)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t *parameters = push;
    parameters[0] = count;
    parameters[1] = ((const sphere_state *)user)->count;
    workgroups[0] = (count - 1U) / 256U + 1U;
    workgroups[1] = 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status sphere_batch(sulfur_math_context *context, bool wide,
                                  const void *rays, uint64_t ray_count,
                                  const void *spheres, uint32_t sphere_count, void *hits)
{
    if (rays == NULL || hits == NULL || ray_count == 0U ||
        (sphere_count != 0U && spheres == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t ray_size = wide ? sizeof(sulfur_rayd) : sizeof(sulfur_rayf);
    const uint64_t sphere_size = wide ? sizeof(sulfur_sphered) : sizeof(sulfur_spheref);
    const uint64_t hit_size = wide ? sizeof(sulfur_sphere_hitd) : sizeof(sulfur_sphere_hitf);
    uint64_t ray_bytes = 0U;
    uint64_t sphere_bytes = 0U;
    uint64_t hit_bytes = 0U;
    if (!sulfur_math_mul_u64(ray_count, ray_size, &ray_bytes) ||
        !sulfur_math_mul_u64(sphere_count, sphere_size, &sphere_bytes) ||
        !sulfur_math_mul_u64(ray_count, hit_size, &hit_bytes) ||
        ray_bytes > SIZE_MAX || sphere_bytes > SIZE_MAX || hit_bytes > SIZE_MAX ||
        sulfur_math_ranges_overlap(rays, ray_bytes, hits, hit_bytes) ||
        sulfur_math_ranges_overlap(spheres, sphere_bytes, hits, hit_bytes)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const double operation_started = sulfur_math_now();
    const double work_ops = (double)ray_count * (double)sphere_count * 32.0;
    const uint64_t transfer = ray_bytes <= UINT64_MAX - sphere_bytes &&
                              ray_bytes + sphere_bytes <= UINT64_MAX - hit_bytes
        ? ray_bytes + sphere_bytes + hit_bytes : UINT64_MAX;
    if (sphere_count != 0U && context != NULL &&
        sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_GEOMETRY, wide,
                                    work_ops, transfer)) {
        const uint64_t gpu_ray_size = wide ? sizeof(sphere_ray_f64) : sizeof(sphere_ray_f32);
        const uint64_t gpu_sphere_size = wide ? sizeof(double) * 4U : sizeof(float) * 4U;
        const uint64_t gpu_hit_size = wide ? sizeof(sphere_hit_f64) : sizeof(sphere_hit_f32);
        if (ray_count <= SIZE_MAX / gpu_ray_size &&
            sphere_count <= SIZE_MAX / gpu_sphere_size &&
            ray_count <= SIZE_MAX / gpu_hit_size) {
            void *gpu_rays = malloc((size_t)(ray_count * gpu_ray_size));
            void *gpu_spheres = malloc((size_t)(sphere_count * gpu_sphere_size));
            void *gpu_hits = malloc((size_t)(ray_count * gpu_hit_size));
            if (gpu_rays == NULL || gpu_spheres == NULL || gpu_hits == NULL) {
                free(gpu_rays);
                free(gpu_spheres);
                free(gpu_hits);
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            if (wide) {
                const sulfur_rayd *source_rays = rays;
                const sulfur_sphered *source_spheres = spheres;
                sphere_ray_f64 *packed_rays = gpu_rays;
                double (*packed_spheres)[4] = gpu_spheres;
                for (uint64_t i = 0U; i < ray_count; ++i) {
                    packed_rays[i] = (sphere_ray_f64){
                        .origin = {source_rays[i].origin.x, source_rays[i].origin.y,
                                   source_rays[i].origin.z, 0.0},
                        .direction = {source_rays[i].direction.x, source_rays[i].direction.y,
                                      source_rays[i].direction.z, 0.0},
                    };
                }
                for (uint32_t i = 0U; i < sphere_count; ++i) {
                    packed_spheres[i][0] = source_spheres[i].center.x;
                    packed_spheres[i][1] = source_spheres[i].center.y;
                    packed_spheres[i][2] = source_spheres[i].center.z;
                    packed_spheres[i][3] = source_spheres[i].radius;
                }
            } else {
                const sulfur_rayf *source_rays = rays;
                const sulfur_spheref *source_spheres = spheres;
                sphere_ray_f32 *packed_rays = gpu_rays;
                float (*packed_spheres)[4] = gpu_spheres;
                for (uint64_t i = 0U; i < ray_count; ++i) {
                    packed_rays[i] = (sphere_ray_f32){
                        .origin = {source_rays[i].origin.x, source_rays[i].origin.y,
                                   source_rays[i].origin.z, 0.0f},
                        .direction = {source_rays[i].direction.x, source_rays[i].direction.y,
                                      source_rays[i].direction.z, 0.0f},
                    };
                }
                for (uint32_t i = 0U; i < sphere_count; ++i) {
                    packed_spheres[i][0] = source_spheres[i].center.x;
                    packed_spheres[i][1] = source_spheres[i].center.y;
                    packed_spheres[i][2] = source_spheres[i].center.z;
                    packed_spheres[i][3] = source_spheres[i].radius;
                }
            }
            const sulfur_compute_binding_desc descriptions[3] = {
                {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                 .access = SULFUR_COMPUTE_READ},
                {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                 .access = SULFUR_COMPUTE_READ},
                {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                 .access = SULFUR_COMPUTE_WRITE},
            };
            const sulfur_compute_program_desc program_desc = {
                .spirv = wide ? (const void *)sulfur_math_ray_sphere_fp64_spirv :
                                (const void *)sulfur_math_ray_sphere_fp32_spirv,
                .spirv_size = wide ? sizeof(sulfur_math_ray_sphere_fp64_spirv) :
                                     sizeof(sulfur_math_ray_sphere_fp32_spirv),
                .entry_point = "main",
                .bindings = descriptions,
                .binding_count = 3U,
                .push_constant_size = 2U * sizeof(uint32_t),
                .local_size = {256U, 1U, 1U},
                .required_features = {.float_64 = wide},
            };
            sulfur_compute_program *program = NULL;
            const sulfur_math_program_id id = wide ? SULFUR_MATH_PROG_RAY_SPHERE_F64 :
                                                   SULFUR_MATH_PROG_RAY_SPHERE_F32;
            sulfur_status status = sulfur_math_get_program(context, id, &program_desc, &program);
            if (status == SULFUR_STATUS_SUCCESS) {
                const sulfur_scheduler_binding bindings[3] = {
                    {.binding = 0U, .input = gpu_rays,
                     .bytes_per_element = gpu_ray_size},
                    {.binding = 1U, .input = gpu_spheres,
                     .shared_bytes = (uint64_t)sphere_count * gpu_sphere_size},
                    {.binding = 2U, .output = gpu_hits,
                     .bytes_per_element = gpu_hit_size},
                };
                sphere_state state = {.count = sphere_count};
                const sulfur_scheduler_workload workload = {
                    .program = program,
                    .element_count = ray_count,
                    .bindings = bindings,
                    .binding_count = 3U,
                    .partition = sphere_partition,
                    .user = &state,
                    .profile_key = ((uint64_t)wide << 48U) ^ sphere_count ^ 0x53504852ULL,
                };
                sulfur_math_begin_operation(context);
                status = sulfur_math_execute_scheduled(context, SULFUR_MATH_CLASS_GEOMETRY,
                                                       wide, work_ops, transfer, &workload);
                if (status == SULFUR_STATUS_SUCCESS) {
                    if (wide) {
                        sulfur_sphere_hitd *destination = hits;
                        const sphere_hit_f64 *packed = gpu_hits;
                        for (uint64_t i = 0U; i < ray_count; ++i) {
                            destination[i] = (sulfur_sphere_hitd){packed[i].t, packed[i].count,
                                                                   packed[i].sphere};
                        }
                    } else {
                        sulfur_sphere_hitf *destination = hits;
                        const sphere_hit_f32 *packed = gpu_hits;
                        for (uint64_t i = 0U; i < ray_count; ++i) {
                            destination[i] = (sulfur_sphere_hitf){packed[i].t, packed[i].count,
                                                                   packed[i].sphere};
                        }
                    }
                    sulfur_math_end_operation(context, operation_started);
                }
            }
            free(gpu_rays);
            free(gpu_spheres);
            free(gpu_hits);
            if (status == SULFUR_STATUS_SUCCESS) {
                return status;
            }
            if (status != SULFUR_STATUS_UNSUPPORTED) {
                return status;
            }
        }
    }
    const double native_started = sulfur_math_now();
    if (wide) {
        const sulfur_rayd *source_rays = rays;
        const sulfur_sphered *source_spheres = spheres;
        sulfur_sphere_hitd *destination = hits;
        for (uint64_t i = 0U; i < ray_count; ++i) {
            sulfur_sphere_hitd result = {.t = -1.0, .closest_sphere = UINT32_MAX};
            for (uint32_t j = 0U; j < sphere_count; ++j) {
                double t = 0.0;
                if (sulfur_ray_intersect_sphere_f64(source_rays[i], source_spheres[j], &t)) {
                    ++result.hit_count;
                    if (result.closest_sphere == UINT32_MAX || t < result.t) {
                        result.t = t;
                        result.closest_sphere = j;
                    }
                }
            }
            destination[i] = result;
        }
    } else {
        const sulfur_rayf *source_rays = rays;
        const sulfur_spheref *source_spheres = spheres;
        sulfur_sphere_hitf *destination = hits;
        for (uint64_t i = 0U; i < ray_count; ++i) {
            sulfur_sphere_hitf result = {.t = -1.0f, .closest_sphere = UINT32_MAX};
            for (uint32_t j = 0U; j < sphere_count; ++j) {
                float t = 0.0f;
                if (sulfur_ray_intersect_sphere_f32(source_rays[i], source_spheres[j], &t)) {
                    ++result.hit_count;
                    if (result.closest_sphere == UINT32_MAX || t < result.t) {
                        result.t = t;
                        result.closest_sphere = j;
                    }
                }
            }
            destination[i] = result;
        }
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_GEOMETRY, wide, work_ops,
                              transfer, sulfur_math_now() - native_started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ray_intersect_spheres_f32(sulfur_math_context *context,
                                               const sulfur_rayf *rays, uint64_t ray_count,
                                               const sulfur_spheref *spheres,
                                               uint32_t sphere_count,
                                               sulfur_sphere_hitf *hits)
{
    return sphere_batch(context, false, rays, ray_count, spheres, sphere_count, hits);
}

sulfur_status sulfur_ray_intersect_spheres_f64(sulfur_math_context *context,
                                               const sulfur_rayd *rays, uint64_t ray_count,
                                               const sulfur_sphered *spheres,
                                               uint32_t sphere_count,
                                               sulfur_sphere_hitd *hits)
{
    return sphere_batch(context, true, rays, ray_count, spheres, sphere_count, hits);
}
