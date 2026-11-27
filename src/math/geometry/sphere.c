#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/math/geometry/ray_sphere_fp32.inc"
#include "src/math/geometry/ray_sphere_fp64.inc"

static_assert(sizeof(sulfur_rayf) == 6U * sizeof(float), "sulfur_rayf tight layout");
static_assert(sizeof(sulfur_rayd) == 6U * sizeof(double), "sulfur_rayd tight layout");
static_assert(sizeof(sulfur_spheref) == 4U * sizeof(float), "sulfur_spheref tight layout");
static_assert(sizeof(sulfur_sphered) == 4U * sizeof(double), "sulfur_sphered tight layout");
static_assert(sizeof(sulfur_sphere_hitf) == 12U, "sulfur_sphere_hitf std430 layout");
static_assert(sizeof(sulfur_sphere_hitd) == 16U, "sulfur_sphere_hitd std430 layout");

typedef struct sphere_state {
    uint32_t count;
} sphere_state;

typedef struct sphere_native_ctx {
    const void *rays;
    const void *spheres;
    void *hits;
    uint32_t sphere_count;
    bool wide;
} sphere_native_ctx;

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

static void sphere_native_slice(void *user, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const sphere_native_ctx *c = user;
    if (c->wide) {
        const sulfur_rayd *source_rays = c->rays;
        const sulfur_sphered *source_spheres = c->spheres;
        sulfur_sphere_hitd *destination = c->hits;
        for (uint64_t i = begin; i < end; ++i) {
            sulfur_sphere_hitd result = {.t = -1.0, .closest_sphere = UINT32_MAX};
            for (uint32_t j = 0U; j < c->sphere_count; ++j) {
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
        const sulfur_rayf *source_rays = c->rays;
        const sulfur_spheref *source_spheres = c->spheres;
        sulfur_sphere_hitf *destination = c->hits;
        for (uint64_t i = begin; i < end; ++i) {
            sulfur_sphere_hitf result = {.t = -1.0f, .closest_sphere = UINT32_MAX};
            for (uint32_t j = 0U; j < c->sphere_count; ++j) {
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
    const uint64_t strat_key = sulfur_math_workload_key(
        SULFUR_MATH_CLASS_GEOMETRY, 2U, wide ? SULFUR_MATH_F64 : SULFUR_MATH_F32,
        ray_count, sphere_count);
    char reason[128] = {0};
    const sulfur_math_strategy strat = sulfur_math_choose_strategy(
        context, strat_key, work_ops, transfer, ray_count >= 256U && sphere_count != 0U,
        sphere_count != 0U, reason, sizeof(reason));
    const char *excl = NULL;
    if (sphere_count != 0U && strat == SULFUR_MATH_STRATEGY_SCHEDULED) {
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
                {.binding = 0U, .input = rays, .bytes_per_element = ray_size},
                {.binding = 1U, .input = spheres, .shared_bytes = sphere_bytes},
                {.binding = 2U, .output = hits, .bytes_per_element = hit_size},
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
                sulfur_math_end_operation(context, operation_started);
                const bool was_cold = context->last_diagnostics.buffer_allocations > 0U ||
                                      context->last_diagnostics.initialization_seconds > 0.005 ||
                                      context->last_diagnostics.partitions >
                                          context->last_diagnostics.participating_devices;
                const double rec = context->last_diagnostics.upload_seconds +
                                   context->last_diagnostics.compute_host_seconds +
                                   context->last_diagnostics.readback_seconds;
                sulfur_math_observe_strategy(context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED,
                                             rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds,
                                             was_cold);
                snprintf(context->last_diagnostics.variant,
                         sizeof(context->last_diagnostics.variant), "zero-copy-ray-sphere");
                snprintf(context->last_diagnostics.selection_reason,
                         sizeof(context->last_diagnostics.selection_reason), "%s", reason);
                return SULFUR_STATUS_SUCCESS;
            }
            if (status != SULFUR_STATUS_UNSUPPORTED) {
                return status;
            }
        }
        sulfur_math_mark_strategy_unavailable(context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED);
        excl = "scheduled ray-sphere execution unsupported";
    }
    const double native_started = sulfur_math_now();
    sphere_native_ctx nctx = {rays, spheres, hits, sphere_count, wide};
    uint32_t workers = 1U;
    if (sphere_count != 0U &&
        (strat == SULFUR_MATH_STRATEGY_NATIVE_MULTI ||
         (strat == SULFUR_MATH_STRATEGY_SCHEDULED && ray_count >= 256U))) {
        workers = sulfur_native_pool_parallel_for(
            sulfur_math_get_native_pool(context), ray_count, 256U, sphere_native_slice, &nctx);
    } else {
        sphere_native_slice(&nctx, 0U, ray_count, 0U);
    }
    const double elapsed = sulfur_math_now() - native_started;
    const sulfur_math_strategy actual = workers > 1U ? SULFUR_MATH_STRATEGY_NATIVE_MULTI
                                                     : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    sulfur_math_observe_strategy(context, strat_key, actual, elapsed, false);
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_GEOMETRY, wide, work_ops,
                                 transfer, elapsed, workers,
                                 workers > 1U ? "native-multi" : "native-single", reason, excl);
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
