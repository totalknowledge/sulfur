#include "benchmarks/benchmark.h"

#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "benchmarks/intersection/ray_sphere_fp32.inc"
#include "benchmarks/intersection/ray_sphere_fp64.inc"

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

typedef struct sphere_bench {
    bench_config cfg;
    uint64_t ray_count;
    uint32_t sphere_count;
    bool wide;
    void *rays;
    void *spheres;
    void *gpu_rays;
    void *gpu_spheres;
    uint64_t ray_bytes;
    uint64_t sphere_bytes;
    uint64_t hit_bytes;
    uint64_t gpu_ray_bytes;
    uint64_t gpu_sphere_bytes;
    uint64_t gpu_hit_bytes;
} sphere_bench;

typedef struct sphere_backend {
    const sphere_bench *benchmark;
    void *hits;
    void *gpu_hits;
    bench_thread_pool *pool;
    raw_vk_context *raw;
    raw_vk_buffer *raw_rays;
    raw_vk_buffer *raw_spheres;
    raw_vk_buffer *raw_hits;
    raw_vk_pipeline *raw_pipeline;
    sulfur_bench_compute *compute;
    sulfur_buffer *compute_rays;
    sulfur_buffer *compute_spheres;
    sulfur_buffer *compute_hits;
    sulfur_bench_pipeline compute_pipeline;
    sulfur_math_context *math;
} sphere_backend;

static void sphere_native_slice(void *argument, uint64_t begin, uint64_t end, uint32_t worker)
{
    (void)worker;
    sphere_backend *backend = argument;
    const sphere_bench *bench = backend->benchmark;
    if (bench->wide) {
        const sulfur_rayd *rays = bench->rays;
        const sulfur_sphered *spheres = bench->spheres;
        sulfur_sphere_hitd *hits = backend->hits;
        for (uint64_t i = begin; i < end; ++i) {
            sulfur_sphere_hitd hit = {.t = -1.0, .closest_sphere = UINT32_MAX};
            for (uint32_t j = 0U; j < bench->sphere_count; ++j) {
                const double rx = rays[i].origin.x - spheres[j].center.x;
                const double ry = rays[i].origin.y - spheres[j].center.y;
                const double rz = rays[i].origin.z - spheres[j].center.z;
                const double dx = rays[i].direction.x;
                const double dy = rays[i].direction.y;
                const double dz = rays[i].direction.z;
                const double a = dx * dx + dy * dy + dz * dz;
                const double half_b = rx * dx + ry * dy + rz * dz;
                const double c = rx * rx + ry * ry + rz * rz -
                                 spheres[j].radius * spheres[j].radius;
                const double discriminant = half_b * half_b - a * c;
                if (discriminant < 0.0 || a <= 0.0) {
                    continue;
                }
                const double root = sqrt(discriminant);
                double t = (-half_b - root) / a;
                if (t < 0.0) {
                    t = (-half_b + root) / a;
                }
                if (t >= 0.0) {
                    ++hit.hit_count;
                    if (hit.closest_sphere == UINT32_MAX || t < hit.t) {
                        hit.t = t;
                        hit.closest_sphere = j;
                    }
                }
            }
            hits[i] = hit;
        }
    } else {
        const sulfur_rayf *rays = bench->rays;
        const sulfur_spheref *spheres = bench->spheres;
        sulfur_sphere_hitf *hits = backend->hits;
        for (uint64_t i = begin; i < end; ++i) {
            sulfur_sphere_hitf hit = {.t = -1.0f, .closest_sphere = UINT32_MAX};
            for (uint32_t j = 0U; j < bench->sphere_count; ++j) {
                const double rx = (double)rays[i].origin.x - spheres[j].center.x;
                const double ry = (double)rays[i].origin.y - spheres[j].center.y;
                const double rz = (double)rays[i].origin.z - spheres[j].center.z;
                const double dx = rays[i].direction.x;
                const double dy = rays[i].direction.y;
                const double dz = rays[i].direction.z;
                const double a = dx * dx + dy * dy + dz * dz;
                const double half_b = rx * dx + ry * dy + rz * dz;
                const double c = rx * rx + ry * ry + rz * rz -
                                 (double)spheres[j].radius * spheres[j].radius;
                const double discriminant = half_b * half_b - a * c;
                if (discriminant < 0.0 || a <= 0.0) {
                    continue;
                }
                const double root = sqrt(discriminant);
                double t = (-half_b - root) / a;
                if (t < 0.0) {
                    t = (-half_b + root) / a;
                }
                if (t >= 0.0) {
                    ++hit.hit_count;
                    if (hit.closest_sphere == UINT32_MAX || t < hit.t) {
                        hit.t = (float)t;
                        hit.closest_sphere = j;
                    }
                }
            }
            hits[i] = hit;
        }
    }
}

static bool sphere_prepare(const bench_config *cfg, void **raw, bench_workload_info *info,
                           char *error, size_t error_size)
{
    static const uint64_t tests[4] = {1000000U, 16000000U, 256000000U, 1000000000U};
    const uint32_t sphere_count = cfg->sphere_count != 0U ? cfg->sphere_count : 16U;
    const uint64_t ray_count = cfg->intersect_rays != 0U ? cfg->intersect_rays :
                               (tests[cfg->size] - 1U) / sphere_count + 1U;
    const bool wide = cfg->precision == BENCH_PREC_FP64;
    const uint64_t ray_size = wide ? sizeof(sulfur_rayd) : sizeof(sulfur_rayf);
    const uint64_t sphere_size = wide ? sizeof(sulfur_sphered) : sizeof(sulfur_spheref);
    const uint64_t hit_size = wide ? sizeof(sulfur_sphere_hitd) : sizeof(sulfur_sphere_hitf);
    const uint64_t gpu_ray_size = wide ? sizeof(sphere_ray_f64) : sizeof(sphere_ray_f32);
    const uint64_t gpu_sphere_size = wide ? 4U * sizeof(double) : 4U * sizeof(float);
    const uint64_t gpu_hit_size = wide ? sizeof(sphere_hit_f64) : sizeof(sphere_hit_f32);
    uint64_t ray_bytes = 0U, sphere_bytes = 0U, hit_bytes = 0U;
    uint64_t gpu_ray_bytes = 0U, gpu_sphere_bytes = 0U, gpu_hit_bytes = 0U;
    if (ray_count == 0U || !bench_mul_u64(ray_count, ray_size, &ray_bytes) ||
        !bench_mul_u64(sphere_count, sphere_size, &sphere_bytes) ||
        !bench_mul_u64(ray_count, hit_size, &hit_bytes) ||
        !bench_mul_u64(ray_count, gpu_ray_size, &gpu_ray_bytes) ||
        !bench_mul_u64(sphere_count, gpu_sphere_size, &gpu_sphere_bytes) ||
        !bench_mul_u64(ray_count, gpu_hit_size, &gpu_hit_bytes) ||
        ray_bytes > SIZE_MAX || sphere_bytes > SIZE_MAX || hit_bytes > SIZE_MAX ||
        gpu_ray_bytes > SIZE_MAX || gpu_sphere_bytes > SIZE_MAX || gpu_hit_bytes > SIZE_MAX) {
        snprintf(error, error_size, "ray-sphere workload size overflow");
        return false;
    }
    sphere_bench *bench = calloc(1U, sizeof(*bench));
    if (bench == NULL) {
        return false;
    }
    *bench = (sphere_bench){.cfg = *cfg, .ray_count = ray_count,
                            .sphere_count = sphere_count, .wide = wide,
                            .ray_bytes = ray_bytes, .sphere_bytes = sphere_bytes,
                            .hit_bytes = hit_bytes, .gpu_ray_bytes = gpu_ray_bytes,
                            .gpu_sphere_bytes = gpu_sphere_bytes,
                            .gpu_hit_bytes = gpu_hit_bytes};
    bench->rays = malloc((size_t)ray_bytes);
    bench->spheres = malloc((size_t)sphere_bytes);
    bench->gpu_rays = malloc((size_t)gpu_ray_bytes);
    bench->gpu_spheres = malloc((size_t)gpu_sphere_bytes);
    if (bench->rays == NULL || bench->spheres == NULL ||
        bench->gpu_rays == NULL || bench->gpu_spheres == NULL) {
        free(bench->rays); free(bench->spheres);
        free(bench->gpu_rays); free(bench->gpu_spheres); free(bench);
        snprintf(error, error_size, "ray-sphere host allocation failed");
        return false;
    }
    for (uint32_t j = 0U; j < sphere_count; ++j) {
        const double x = (double)(j % 8U) * 3.0 - 10.5;
        const double y = (double)(j / 8U) * 3.0 - 10.5;
        if (wide) {
            ((sulfur_sphered *)bench->spheres)[j] =
                (sulfur_sphered){.center = {x, y, 20.0}, .radius = 1.0};
            double (*packed)[4] = bench->gpu_spheres;
            packed[j][0] = x; packed[j][1] = y; packed[j][2] = 20.0; packed[j][3] = 1.0;
        } else {
            ((sulfur_spheref *)bench->spheres)[j] =
                (sulfur_spheref){.center = {(float)x, (float)y, 20.0f}, .radius = 1.0f};
            float (*packed)[4] = bench->gpu_spheres;
            packed[j][0] = (float)x; packed[j][1] = (float)y;
            packed[j][2] = 20.0f; packed[j][3] = 1.0f;
        }
    }
    uint64_t rng = cfg->seed ^ 0x5A7E23B4ULL;
    for (uint64_t i = 0U; i < ray_count; ++i) {
        const uint32_t j = (uint32_t)(bench_splitmix64(&rng) % sphere_count);
        const double x = (double)(j % 8U) * 3.0 - 10.5 +
                         (bench_rand_unit(&rng) - 0.5);
        const double y = (double)(j / 8U) * 3.0 - 10.5 +
                         (bench_rand_unit(&rng) - 0.5);
        const double rx = i % 4U == 0U ? x + 30.0 : x;
        if (wide) {
            ((sulfur_rayd *)bench->rays)[i] =
                (sulfur_rayd){.origin = {rx, y, -5.0}, .direction = {0.0, 0.0, 1.0}};
            ((sphere_ray_f64 *)bench->gpu_rays)[i] =
                (sphere_ray_f64){.origin = {rx, y, -5.0, 0.0},
                                 .direction = {0.0, 0.0, 1.0, 0.0}};
        } else {
            ((sulfur_rayf *)bench->rays)[i] =
                (sulfur_rayf){.origin = {(float)rx, (float)y, -5.0f},
                              .direction = {0.0f, 0.0f, 1.0f}};
            ((sphere_ray_f32 *)bench->gpu_rays)[i] =
                (sphere_ray_f32){.origin = {(float)rx, (float)y, -5.0f, 0.0f},
                                 .direction = {0.0f, 0.0f, 1.0f, 0.0f}};
        }
    }
    snprintf(info->description, sizeof(info->description), "%llu rays x %u spheres",
             (unsigned long long)ray_count, sphere_count);
    snprintf(info->precision_label, sizeof(info->precision_label), "%s", wide ? "FP64" : "FP32");
    info->primary_work = (double)ray_count * (double)sphere_count / 1.0e6;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "MTests/s");
    info->secondary_work = (double)(gpu_ray_bytes + gpu_hit_bytes) / 1.0e9;
    snprintf(info->secondary_unit, sizeof(info->secondary_unit), "GB/s");
    info->input_host_bytes = ray_bytes + sphere_bytes;
    info->output_host_bytes = hit_bytes;
    *raw = bench;
    return true;
}

static void sphere_cleanup_backend(void *raw, bench_backend_id kind, void *pointer)
{
    (void)raw; (void)kind;
    sphere_backend *backend = pointer;
    if (backend == NULL) {
        return;
    }
    if (backend->raw != NULL) {
        raw_vk_pipeline_destroy(backend->raw, backend->raw_pipeline);
        raw_vk_buffer_destroy(backend->raw, backend->raw_rays);
        raw_vk_buffer_destroy(backend->raw, backend->raw_spheres);
        raw_vk_buffer_destroy(backend->raw, backend->raw_hits);
        raw_vk_destroy(backend->raw);
    }
    if (backend->compute != NULL) {
        sulfur_bench_pipeline_destroy(&backend->compute_pipeline);
        sulfur_buffer_destroy(backend->compute_rays);
        sulfur_buffer_destroy(backend->compute_spheres);
        sulfur_buffer_destroy(backend->compute_hits);
        sulfur_bench_compute_destroy(backend->compute);
    }
    bench_pool_destroy(backend->pool);
    sulfur_math_context_destroy(backend->math);
    free(backend->gpu_hits);
    free(backend->hits);
    free(backend);
}

static bool sphere_init_backend(void *raw, bench_backend_id kind, void **pointer,
                                bench_init_info *init, char *reason, size_t reason_size)
{
    const sphere_bench *bench = raw;
    sphere_backend *backend = calloc(1U, sizeof(*backend));
    if (backend == NULL) {
        return false;
    }
    backend->benchmark = bench;
    backend->hits = malloc((size_t)bench->hit_bytes);
    if (backend->hits == NULL) {
        sphere_cleanup_backend(raw, kind, backend);
        snprintf(reason, reason_size, "output allocation failed");
        return false;
    }
    init->host_bytes = bench->hit_bytes;
    if (kind == BENCH_BACKEND_NATIVE_MULTI) {
        backend->pool = bench_pool_create(bench->cfg.threads);
        if (backend->pool == NULL) {
            sphere_cleanup_backend(raw, kind, backend);
            snprintf(reason, reason_size, "thread pool failed");
            return false;
        }
    } else if (kind == BENCH_BACKEND_RAW_VULKAN || kind == BENCH_BACKEND_SULFUR_COMPUTE) {
        backend->gpu_hits = malloc((size_t)bench->gpu_hit_bytes);
        if (backend->gpu_hits == NULL) {
            sphere_cleanup_backend(raw, kind, backend);
            snprintf(reason, reason_size, "GPU result staging allocation failed");
            return false;
        }
        init->host_bytes += bench->gpu_hit_bytes;
        const void *spirv = bench->wide ? (const void *)bench_ray_sphere_fp64_spirv :
                                          (const void *)bench_ray_sphere_fp32_spirv;
        const size_t spirv_size = bench->wide ? sizeof(bench_ray_sphere_fp64_spirv) :
                                                sizeof(bench_ray_sphere_fp32_spirv);
        if (kind == BENCH_BACKEND_RAW_VULKAN) {
            raw_vk_device_info info;
            if (!raw_vk_create(bench->cfg.gpu_index, bench->wide, &backend->raw,
                               &info, reason, reason_size)) {
                sphere_cleanup_backend(raw, kind, backend);
                return false;
            }
            if (bench->gpu_ray_bytes > info.max_storage_range ||
                bench->gpu_sphere_bytes > info.max_storage_range ||
                bench->gpu_hit_bytes > info.max_storage_range ||
                !raw_vk_buffer_create(backend->raw, bench->gpu_ray_bytes, true,
                                      &backend->raw_rays) ||
                !raw_vk_buffer_create(backend->raw, bench->gpu_sphere_bytes, true,
                                      &backend->raw_spheres) ||
                !raw_vk_buffer_create(backend->raw, bench->gpu_hit_bytes, true,
                                      &backend->raw_hits) ||
                !raw_vk_pipeline_create(backend->raw, spirv, spirv_size, 3U,
                                        2U * sizeof(uint32_t), &backend->raw_pipeline)) {
                sphere_cleanup_backend(raw, kind, backend);
                snprintf(reason, reason_size, "raw Vulkan setup or buffer range unsupported");
                return false;
            }
        } else {
            sulfur_device_info info;
            if (!sulfur_bench_compute_create(bench->cfg.gpu_index, bench->wide,
                                             &backend->compute, &info, reason, reason_size)) {
                sphere_cleanup_backend(raw, kind, backend);
                return false;
            }
            const sulfur_compute_binding_desc bindings[3] = {
                {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                 .access = SULFUR_COMPUTE_READ},
                {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                 .access = SULFUR_COMPUTE_READ},
                {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                 .access = SULFUR_COMPUTE_WRITE},
            };
            const uint32_t local_size[3] = {256U, 1U, 1U};
            if (bench->gpu_ray_bytes > info.limits.max_storage_buffer_range ||
                bench->gpu_sphere_bytes > info.limits.max_storage_buffer_range ||
                bench->gpu_hit_bytes > info.limits.max_storage_buffer_range ||
                !sulfur_bench_buffer_create(backend->compute, bench->gpu_ray_bytes,
                                            &backend->compute_rays) ||
                !sulfur_bench_buffer_create(backend->compute, bench->gpu_sphere_bytes,
                                            &backend->compute_spheres) ||
                !sulfur_bench_buffer_create(backend->compute, bench->gpu_hit_bytes,
                                            &backend->compute_hits) ||
                !sulfur_bench_pipeline_create(backend->compute, spirv, spirv_size,
                                              bindings, 3U, 2U * sizeof(uint32_t), local_size,
                                              0U, bench->wide, &backend->compute_pipeline)) {
                sphere_cleanup_backend(raw, kind, backend);
                snprintf(reason, reason_size, "Sulfur Compute setup or buffer range unsupported");
                return false;
            }
        }
        init->device_bytes = bench->gpu_ray_bytes + bench->gpu_sphere_bytes +
                             bench->gpu_hit_bytes;
    } else if (kind == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&backend->math) != SULFUR_STATUS_SUCCESS) {
            sphere_cleanup_backend(raw, kind, backend);
            snprintf(reason, reason_size, "Math context creation failed");
            return false;
        }
    }
    *pointer = backend;
    return true;
}

static bool sphere_run_once(void *raw, bench_backend_id kind, void *pointer,
                            bench_run_timing *timing, char *error, size_t error_size)
{
    const sphere_bench *bench = raw;
    sphere_backend *backend = pointer;
    const double started = bench_now_seconds();
    if (kind == BENCH_BACKEND_NATIVE_SINGLE || kind == BENCH_BACKEND_NATIVE_MULTI) {
        if (kind == BENCH_BACKEND_NATIVE_MULTI) {
            bench_pool_parallel_for(backend->pool, bench->ray_count, sphere_native_slice, backend);
        } else {
            sphere_native_slice(backend, 0U, bench->ray_count, 0U);
        }
        timing->total_s = bench_now_seconds() - started;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    if (kind == BENCH_BACKEND_RAW_VULKAN || kind == BENCH_BACKEND_SULFUR_COMPUTE) {
        const uint32_t push[2] = {(uint32_t)bench->ray_count, bench->sphere_count};
        const uint32_t workgroups = (uint32_t)((bench->ray_count - 1U) / 256U + 1U);
        bool success = false;
        if (bench->ray_count > UINT32_MAX || workgroups == 0U) {
            snprintf(error, error_size, "GPU ray count exceeds shader limit");
            return false;
        }
        if (kind == BENCH_BACKEND_RAW_VULKAN) {
            raw_vk_buffer *buffers[3] = {backend->raw_rays, backend->raw_spheres,
                                         backend->raw_hits};
            const raw_vk_dispatch_step step = {
                backend->raw_pipeline, buffers, 3U, push, sizeof(push), {workgroups, 1U, 1U},
            };
            success = raw_vk_upload(backend->raw, backend->raw_rays, bench->gpu_rays,
                                    bench->gpu_ray_bytes, &timing->upload_s) &&
                      raw_vk_upload(backend->raw, backend->raw_spheres, bench->gpu_spheres,
                                    bench->gpu_sphere_bytes, &timing->upload_s) &&
                      raw_vk_execute_steps(backend->raw, &step, 1U,
                                           &timing->compute_host_s,
                                           &timing->compute_device_s) &&
                      raw_vk_readback(backend->raw, backend->raw_hits, backend->gpu_hits,
                                      bench->gpu_hit_bytes, &timing->readback_s);
            timing->has_device_time = raw_vk_info(backend->raw)->supports_timestamps;
        } else {
            sulfur_buffer *buffers[3] = {backend->compute_rays, backend->compute_spheres,
                                         backend->compute_hits};
            const uint64_t sizes[3] = {bench->gpu_ray_bytes, bench->gpu_sphere_bytes,
                                       bench->gpu_hit_bytes};
            const sulfur_bench_step step = {
                &backend->compute_pipeline, buffers, sizes, 3U, push, sizeof(push),
                {workgroups, 1U, 1U},
            };
            success = sulfur_bench_upload(backend->compute, backend->compute_rays,
                                          bench->gpu_rays, bench->gpu_ray_bytes,
                                          &timing->upload_s) &&
                      sulfur_bench_upload(backend->compute, backend->compute_spheres,
                                          bench->gpu_spheres, bench->gpu_sphere_bytes,
                                          &timing->upload_s) &&
                      sulfur_bench_execute_steps(&step, 1U, &timing->compute_host_s,
                                                 &timing->compute_device_s,
                                                 &timing->has_device_time) &&
                      sulfur_bench_readback(backend->compute, backend->compute_hits,
                                            backend->gpu_hits, bench->gpu_hit_bytes,
                                            &timing->readback_s);
        }
        if (!success) {
            snprintf(error, error_size, "ray-sphere GPU execution failed");
            return false;
        }
        if (bench->wide) {
            sulfur_sphere_hitd *destination = backend->hits;
            const sphere_hit_f64 *source = backend->gpu_hits;
            for (uint64_t i = 0U; i < bench->ray_count; ++i) {
                destination[i] = (sulfur_sphere_hitd){source[i].t, source[i].count,
                                                      source[i].sphere};
            }
        } else {
            sulfur_sphere_hitf *destination = backend->hits;
            const sphere_hit_f32 *source = backend->gpu_hits;
            for (uint64_t i = 0U; i < bench->ray_count; ++i) {
                destination[i] = (sulfur_sphere_hitf){source[i].t, source[i].count,
                                                      source[i].sphere};
            }
        }
        timing->total_s = bench_now_seconds() - started;
        return true;
    }
    const sulfur_status status = bench->wide
        ? sulfur_ray_intersect_spheres_f64(backend->math, bench->rays, bench->ray_count,
                                          bench->spheres, bench->sphere_count, backend->hits)
        : sulfur_ray_intersect_spheres_f32(backend->math, bench->rays, bench->ray_count,
                                          bench->spheres, bench->sphere_count, backend->hits);
    timing->total_s = bench_now_seconds() - started;
    timing->compute_host_s = timing->total_s;
    if (status != SULFUR_STATUS_SUCCESS) {
        snprintf(error, error_size, "Sulfur ray-sphere: %s", sulfur_status_string(status));
        return false;
    }
    bench_apply_sulfur_diag(backend->math, timing);
    return true;
}

static void sphere_verify(void *raw, bench_backend_id kind, void *pointer,
                          bench_verify_info *result)
{
    (void)kind;
    const sphere_bench *bench = raw;
    const sphere_backend *backend = pointer;
    const uint64_t checked = bench->ray_count <= 1000000U ? bench->ray_count : 8192U;
    double max_error = 0.0;
    bool good = true;
    for (uint64_t sample = 0U; sample < checked; ++sample) {
        const uint64_t i = checked == bench->ray_count ? sample :
                           (sample * bench->ray_count) / checked;
        sphere_backend reference = {.benchmark = bench};
        sulfur_sphere_hitd expected_d = {0};
        sulfur_sphere_hitf expected_f = {0};
        reference.hits = bench->wide ? (void *)&expected_d : (void *)&expected_f;
        if (bench->wide) {
            sulfur_rayd *ray = bench->rays;
            const sphere_bench one = {.wide = true, .ray_count = 1U,
                                      .sphere_count = bench->sphere_count,
                                      .rays = &ray[i], .spheres = bench->spheres};
            reference.benchmark = &one;
            sphere_native_slice(&reference, 0U, 1U, 0U);
            const sulfur_sphere_hitd actual = ((const sulfur_sphere_hitd *)backend->hits)[i];
            const double error = fabs(actual.t - expected_d.t);
            if (error > max_error) max_error = error;
            if (actual.hit_count != expected_d.hit_count ||
                actual.closest_sphere != expected_d.closest_sphere || error > 1.0e-8) {
                good = false;
            }
        } else {
            sulfur_rayf *ray = bench->rays;
            const sphere_bench one = {.wide = false, .ray_count = 1U,
                                      .sphere_count = bench->sphere_count,
                                      .rays = &ray[i], .spheres = bench->spheres};
            reference.benchmark = &one;
            sphere_native_slice(&reference, 0U, 1U, 0U);
            const sulfur_sphere_hitf actual = ((const sulfur_sphere_hitf *)backend->hits)[i];
            const double error = fabs((double)actual.t - expected_f.t);
            if (error > max_error) max_error = error;
            if (actual.hit_count != expected_f.hit_count ||
                actual.closest_sphere != expected_f.closest_sphere || error > 1.0e-4) {
                good = false;
            }
        }
    }
    result->passed = good;
    result->max_abs_err = max_error;
    snprintf(result->summary, sizeof(result->summary), "checked=%llu max_abs=%.2e",
             (unsigned long long)checked, max_error);
}

static void sphere_destroy(void *raw)
{
    sphere_bench *bench = raw;
    if (bench == NULL) {
        return;
    }
    free(bench->rays);
    free(bench->spheres);
    free(bench->gpu_rays);
    free(bench->gpu_spheres);
    free(bench);
}

const bench_descriptor *bench_ray_sphere_descriptor(void)
{
    static const bench_descriptor descriptor = {
        .name = "ray-sphere",
        .title = "Batched Ray-Sphere Intersection",
        .discipline = "Computational Geometry",
        .size_summary = "small=1M, medium=16M, large=256M, extreme=1B tests",
        .prepare = sphere_prepare,
        .init_backend = sphere_init_backend,
        .run_once = sphere_run_once,
        .verify = sphere_verify,
        .cleanup_backend = sphere_cleanup_backend,
        .destroy = sphere_destroy,
    };
    return &descriptor;
}
