#include "benchmarks/benchmark.h"

#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "benchmarks/intersection/nearest_fp32.inc"
#include "benchmarks/intersection/nearest_fp64.inc"

typedef struct nearest_hit_gpu_f64 {
    double distance;
    uint32_t index;
    uint32_t pad;
} nearest_hit_gpu_f64;

typedef struct nearest_bench {
    bench_config cfg;
    uint32_t point_count;
    uint64_t query_count;
    bool wide;
    void *points;
    void *queries;
    void *gpu_points;
    void *gpu_queries;
    uint64_t point_bytes;
    uint64_t query_bytes;
    uint64_t hit_bytes;
    uint64_t gpu_point_bytes;
    uint64_t gpu_query_bytes;
} nearest_bench;

typedef struct nearest_backend {
    const nearest_bench *bench;
    void *hits;
    bench_thread_pool *pool;
    raw_vk_context *raw;
    raw_vk_buffer *raw_points;
    raw_vk_buffer *raw_queries;
    raw_vk_buffer *raw_hits;
    raw_vk_pipeline *raw_pipeline;
    sulfur_bench_compute *compute;
    sulfur_buffer *compute_points;
    sulfur_buffer *compute_queries;
    sulfur_buffer *compute_hits;
    sulfur_bench_pipeline compute_pipeline;
    sulfur_math_context *math;
} nearest_backend;

static void nearest_native_slice(void *argument, uint64_t first, uint64_t end, uint32_t worker)
{
    (void)worker;
    nearest_backend *backend = argument;
    const nearest_bench *bench = backend->bench;
    if (bench->wide) {
        const sulfur_vec3d *points = bench->points;
        const sulfur_vec3d *queries = bench->queries;
        sulfur_nearest_hitd *hits = backend->hits;
        for (uint64_t i = first; i < end; ++i) {
            double closest = INFINITY;
            uint32_t index = UINT32_MAX;
            for (uint32_t j = 0U; j < bench->point_count; ++j) {
                const double x = queries[i].x - points[j].x;
                const double y = queries[i].y - points[j].y;
                const double z = queries[i].z - points[j].z;
                const double squared = x * x + y * y + z * z;
                if (squared < closest || (squared == closest && j < index)) {
                    closest = squared;
                    index = j;
                }
            }
            hits[i] = (sulfur_nearest_hitd){sqrt(closest), index};
        }
    } else {
        const sulfur_vec3f *points = bench->points;
        const sulfur_vec3f *queries = bench->queries;
        sulfur_nearest_hitf *hits = backend->hits;
        for (uint64_t i = first; i < end; ++i) {
            double closest = INFINITY;
            uint32_t index = UINT32_MAX;
            for (uint32_t j = 0U; j < bench->point_count; ++j) {
                const double x = (double)queries[i].x - points[j].x;
                const double y = (double)queries[i].y - points[j].y;
                const double z = (double)queries[i].z - points[j].z;
                const double squared = x * x + y * y + z * z;
                if (squared < closest || (squared == closest && j < index)) {
                    closest = squared;
                    index = j;
                }
            }
            hits[i] = (sulfur_nearest_hitf){(float)sqrt(closest), index};
        }
    }
}

static bool nearest_prepare(const bench_config *cfg, void **raw, bench_workload_info *info,
                            char *error, size_t error_size)
{
    static const uint32_t counts[4] = {1024U, 4096U, 16384U, 32768U};
    const uint32_t point_count = cfg->nearest_points != 0U ? cfg->nearest_points :
                                 counts[cfg->size];
    const uint64_t query_count = cfg->nearest_queries != 0U ? cfg->nearest_queries :
                                 counts[cfg->size];
    const bool wide = cfg->precision == BENCH_PREC_FP64;
    const uint64_t point_size = wide ? sizeof(sulfur_vec3d) : sizeof(sulfur_vec3f);
    const uint64_t hit_size = wide ? sizeof(sulfur_nearest_hitd) :
                                     sizeof(sulfur_nearest_hitf);
    const uint64_t gpu_point_size = wide ? 4U * sizeof(double) : 4U * sizeof(float);
    uint64_t point_bytes = 0U, query_bytes = 0U, hit_bytes = 0U;
    uint64_t gpu_point_bytes = 0U, gpu_query_bytes = 0U;
    if (!bench_mul_u64(point_count, point_size, &point_bytes) ||
        !bench_mul_u64(query_count, point_size, &query_bytes) ||
        !bench_mul_u64(query_count, hit_size, &hit_bytes) ||
        !bench_mul_u64(point_count, gpu_point_size, &gpu_point_bytes) ||
        !bench_mul_u64(query_count, gpu_point_size, &gpu_query_bytes) ||
        point_bytes > SIZE_MAX || query_bytes > SIZE_MAX || hit_bytes > SIZE_MAX ||
        gpu_point_bytes > SIZE_MAX || gpu_query_bytes > SIZE_MAX) {
        snprintf(error, error_size, "nearest-neighbor size overflow");
        return false;
    }
    nearest_bench *bench = calloc(1U, sizeof(*bench));
    if (bench == NULL) {
        return false;
    }
    *bench = (nearest_bench){.cfg = *cfg, .point_count = point_count,
                             .query_count = query_count, .wide = wide,
                             .point_bytes = point_bytes, .query_bytes = query_bytes,
                             .hit_bytes = hit_bytes, .gpu_point_bytes = gpu_point_bytes,
                             .gpu_query_bytes = gpu_query_bytes};
    bench->points = malloc((size_t)point_bytes);
    bench->queries = malloc((size_t)query_bytes);
    bench->gpu_points = malloc((size_t)gpu_point_bytes);
    bench->gpu_queries = malloc((size_t)gpu_query_bytes);
    if (bench->points == NULL || bench->queries == NULL ||
        bench->gpu_points == NULL || bench->gpu_queries == NULL) {
        free(bench->points); free(bench->queries);
        free(bench->gpu_points); free(bench->gpu_queries); free(bench);
        snprintf(error, error_size, "nearest-neighbor host allocation failed");
        return false;
    }
    uint64_t rng = cfg->seed ^ 0x4E454152455354ULL;
    for (uint32_t i = 0U; i < point_count; ++i) {
        const double x = (double)(i % 128U) * 2.0;
        const double y = (double)((i / 128U) % 128U) * 2.0;
        const double z = (double)(i / 16384U) * 2.0;
        if (wide) {
            ((sulfur_vec3d *)bench->points)[i] = (sulfur_vec3d){x, y, z};
            double (*packed)[4] = bench->gpu_points;
            packed[i][0] = x; packed[i][1] = y; packed[i][2] = z; packed[i][3] = 0.0;
        } else {
            ((sulfur_vec3f *)bench->points)[i] =
                (sulfur_vec3f){(float)x, (float)y, (float)z};
            float (*packed)[4] = bench->gpu_points;
            packed[i][0] = (float)x; packed[i][1] = (float)y;
            packed[i][2] = (float)z; packed[i][3] = 0.0f;
        }
    }
    for (uint64_t i = 0U; i < query_count; ++i) {
        const uint32_t j = (uint32_t)(bench_splitmix64(&rng) % point_count);
        const double x = (double)(j % 128U) * 2.0 + 0.17;
        const double y = (double)((j / 128U) % 128U) * 2.0 + 0.29;
        const double z = (double)(j / 16384U) * 2.0 + 0.41;
        if (wide) {
            ((sulfur_vec3d *)bench->queries)[i] = (sulfur_vec3d){x, y, z};
            double (*packed)[4] = bench->gpu_queries;
            packed[i][0] = x; packed[i][1] = y; packed[i][2] = z; packed[i][3] = 0.0;
        } else {
            ((sulfur_vec3f *)bench->queries)[i] =
                (sulfur_vec3f){(float)x, (float)y, (float)z};
            float (*packed)[4] = bench->gpu_queries;
            packed[i][0] = (float)x; packed[i][1] = (float)y;
            packed[i][2] = (float)z; packed[i][3] = 0.0f;
        }
    }
    snprintf(info->description, sizeof(info->description), "%u points x %llu queries",
             point_count, (unsigned long long)query_count);
    snprintf(info->precision_label, sizeof(info->precision_label), "%s", wide ? "FP64" : "FP32");
    info->primary_work = (double)query_count / 1.0e6;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "MQueries/s");
    info->secondary_work = (double)query_count * point_count / 1.0e6;
    snprintf(info->secondary_unit, sizeof(info->secondary_unit), "MTests/s");
    info->input_host_bytes = point_bytes + query_bytes;
    info->output_host_bytes = hit_bytes;
    *raw = bench;
    return true;
}

static void nearest_cleanup_backend(void *raw, bench_backend_id kind, void *pointer)
{
    (void)raw; (void)kind;
    nearest_backend *backend = pointer;
    if (backend == NULL) {
        return;
    }
    if (backend->raw != NULL) {
        raw_vk_pipeline_destroy(backend->raw, backend->raw_pipeline);
        raw_vk_buffer_destroy(backend->raw, backend->raw_queries);
        raw_vk_buffer_destroy(backend->raw, backend->raw_points);
        raw_vk_buffer_destroy(backend->raw, backend->raw_hits);
        raw_vk_destroy(backend->raw);
    }
    if (backend->compute != NULL) {
        sulfur_bench_pipeline_destroy(&backend->compute_pipeline);
        sulfur_buffer_destroy(backend->compute_queries);
        sulfur_buffer_destroy(backend->compute_points);
        sulfur_buffer_destroy(backend->compute_hits);
        sulfur_bench_compute_destroy(backend->compute);
    }
    bench_pool_destroy(backend->pool);
    sulfur_math_context_destroy(backend->math);
    free(backend->hits);
    free(backend);
}

static bool nearest_init_backend(void *raw, bench_backend_id kind, void **pointer,
                                 bench_init_info *init, char *reason, size_t reason_size)
{
    const nearest_bench *bench = raw;
    nearest_backend *backend = calloc(1U, sizeof(*backend));
    if (backend == NULL) {
        return false;
    }
    backend->bench = bench;
    backend->hits = malloc((size_t)bench->hit_bytes);
    if (backend->hits == NULL) {
        nearest_cleanup_backend(raw, kind, backend);
        snprintf(reason, reason_size, "output allocation failed");
        return false;
    }
    init->host_bytes = bench->hit_bytes;
    if (kind == BENCH_BACKEND_NATIVE_MULTI) {
        backend->pool = bench_pool_create(bench->cfg.threads);
        if (backend->pool == NULL) {
            nearest_cleanup_backend(raw, kind, backend);
            snprintf(reason, reason_size, "thread pool failed");
            return false;
        }
    } else if (kind == BENCH_BACKEND_RAW_VULKAN || kind == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (bench->query_count > UINT32_MAX) {
            nearest_cleanup_backend(raw, kind, backend);
            snprintf(reason, reason_size, "query count exceeds shader limit");
            return false;
        }
        const uint64_t hit_bytes = bench->query_count *
            (bench->wide ? sizeof(nearest_hit_gpu_f64) : sizeof(sulfur_nearest_hitf));
        const void *spirv = bench->wide ? (const void *)bench_nearest_fp64_spirv :
                                          (const void *)bench_nearest_fp32_spirv;
        const size_t spirv_size = bench->wide ? sizeof(bench_nearest_fp64_spirv) :
                                                sizeof(bench_nearest_fp32_spirv);
        if (kind == BENCH_BACKEND_RAW_VULKAN) {
            raw_vk_device_info device_info;
            if (!raw_vk_create(bench->cfg.gpu_index, bench->wide, &backend->raw,
                               &device_info, reason, reason_size)) {
                nearest_cleanup_backend(raw, kind, backend);
                return false;
            }
            if (bench->gpu_query_bytes > device_info.max_storage_range ||
                bench->gpu_point_bytes > device_info.max_storage_range ||
                hit_bytes > device_info.max_storage_range ||
                !raw_vk_buffer_create(backend->raw, bench->gpu_query_bytes, true,
                                      &backend->raw_queries) ||
                !raw_vk_buffer_create(backend->raw, bench->gpu_point_bytes, true,
                                      &backend->raw_points) ||
                !raw_vk_buffer_create(backend->raw, hit_bytes, true,
                                      &backend->raw_hits) ||
                !raw_vk_pipeline_create(backend->raw, spirv, spirv_size, 3U,
                                        2U * sizeof(uint32_t), &backend->raw_pipeline)) {
                nearest_cleanup_backend(raw, kind, backend);
                snprintf(reason, reason_size, "raw Vulkan setup or buffer range unsupported");
                return false;
            }
        } else {
            sulfur_device_information device_info;
            if (!sulfur_bench_compute_create(bench->cfg.gpu_index, bench->wide,
                                             &backend->compute, &device_info,
                                             reason, reason_size)) {
                nearest_cleanup_backend(raw, kind, backend);
                return false;
            }
            const sulfur_compute_binding_description bindings[3] = {
                {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                 .access = SULFUR_COMPUTE_READ},
                {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                 .access = SULFUR_COMPUTE_READ},
                {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                 .access = SULFUR_COMPUTE_WRITE},
            };
            const uint32_t local[3] = {256U, 1U, 1U};
            if (bench->gpu_query_bytes > device_info.limits.max_storage_buffer_range ||
                bench->gpu_point_bytes > device_info.limits.max_storage_buffer_range ||
                hit_bytes > device_info.limits.max_storage_buffer_range ||
                !sulfur_bench_buffer_create(backend->compute, bench->gpu_query_bytes,
                                            &backend->compute_queries) ||
                !sulfur_bench_buffer_create(backend->compute, bench->gpu_point_bytes,
                                            &backend->compute_points) ||
                !sulfur_bench_buffer_create(backend->compute, hit_bytes,
                                            &backend->compute_hits) ||
                !sulfur_bench_pipeline_create(backend->compute, spirv, spirv_size,
                                              bindings, 3U, 2U * sizeof(uint32_t), local, 0U,
                                              bench->wide, &backend->compute_pipeline)) {
                nearest_cleanup_backend(raw, kind, backend);
                snprintf(reason, reason_size, "Sulfur Compute setup or buffer range unsupported");
                return false;
            }
        }
        init->device_bytes = bench->gpu_query_bytes + bench->gpu_point_bytes + hit_bytes;
    } else if (kind == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&backend->math) != SULFUR_STATUS_SUCCESS) {
            nearest_cleanup_backend(raw, kind, backend);
            snprintf(reason, reason_size, "Math context creation failed");
            return false;
        }
    }
    *pointer = backend;
    return true;
}

static bool nearest_run_once(void *raw, bench_backend_id kind, void *pointer,
                             bench_run_timing *timing, char *error, size_t error_size)
{
    const nearest_bench *bench = raw;
    nearest_backend *backend = pointer;
    const double started = bench_now_seconds();
    if (kind == BENCH_BACKEND_NATIVE_SINGLE || kind == BENCH_BACKEND_NATIVE_MULTI) {
        if (kind == BENCH_BACKEND_NATIVE_MULTI) {
            bench_pool_parallel_for(backend->pool, bench->query_count,
                                    nearest_native_slice, backend);
        } else {
            nearest_native_slice(backend, 0U, bench->query_count, 0U);
        }
        timing->total_s = bench_now_seconds() - started;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    if (kind == BENCH_BACKEND_RAW_VULKAN || kind == BENCH_BACKEND_SULFUR_COMPUTE) {
        const uint64_t hit_bytes = bench->query_count *
            (bench->wide ? sizeof(nearest_hit_gpu_f64) : sizeof(sulfur_nearest_hitf));
        const uint32_t push[2] = {(uint32_t)bench->query_count, bench->point_count};
        const uint32_t groups = (uint32_t)((bench->query_count - 1U) / 256U + 1U);
        bool success = false;
        if (kind == BENCH_BACKEND_RAW_VULKAN) {
            raw_vk_buffer *buffers[3] = {backend->raw_queries, backend->raw_points,
                                         backend->raw_hits};
            const raw_vk_dispatch_step step = {
                backend->raw_pipeline, buffers, 3U, push, sizeof(push), {groups, 1U, 1U},
            };
            success = raw_vk_upload(backend->raw, backend->raw_queries, bench->gpu_queries,
                                    bench->gpu_query_bytes, &timing->upload_s) &&
                      raw_vk_upload(backend->raw, backend->raw_points, bench->gpu_points,
                                    bench->gpu_point_bytes, &timing->upload_s) &&
                      raw_vk_execute_steps(backend->raw, &step, 1U,
                                           &timing->compute_host_s,
                                           &timing->compute_device_s) &&
                      raw_vk_readback(backend->raw, backend->raw_hits, backend->hits,
                                      hit_bytes, &timing->readback_s);
            timing->has_device_time = raw_vk_info(backend->raw)->supports_timestamps;
        } else {
            sulfur_buffer *buffers[3] = {backend->compute_queries, backend->compute_points,
                                         backend->compute_hits};
            const uint64_t sizes[3] = {bench->gpu_query_bytes, bench->gpu_point_bytes,
                                       hit_bytes};
            const sulfur_bench_step step = {
                &backend->compute_pipeline, buffers, sizes, 3U, push, sizeof(push),
                {groups, 1U, 1U},
            };
            success = sulfur_bench_upload(backend->compute, backend->compute_queries,
                                          bench->gpu_queries, bench->gpu_query_bytes,
                                          &timing->upload_s) &&
                      sulfur_bench_upload(backend->compute, backend->compute_points,
                                          bench->gpu_points, bench->gpu_point_bytes,
                                          &timing->upload_s) &&
                      sulfur_bench_execute_steps(&step, 1U, &timing->compute_host_s,
                                                 &timing->compute_device_s,
                                                 &timing->has_device_time) &&
                      sulfur_bench_readback(backend->compute, backend->compute_hits,
                                            backend->hits, hit_bytes, &timing->readback_s);
        }
        if (!success) {
            snprintf(error, error_size, "nearest-neighbor GPU execution failed");
            return false;
        }
        timing->total_s = bench_now_seconds() - started;
        return true;
    }
    const sulfur_status status = bench->wide
        ? sulfur_nearest_neighbors_f64(backend->math, bench->points, bench->point_count,
                                       bench->queries, bench->query_count, backend->hits)
        : sulfur_nearest_neighbors_f32(backend->math, bench->points, bench->point_count,
                                       bench->queries, bench->query_count, backend->hits);
    timing->total_s = bench_now_seconds() - started;
    timing->compute_host_s = timing->total_s;
    if (status != SULFUR_STATUS_SUCCESS) {
        snprintf(error, error_size, "Sulfur nearest neighbor: %s", sulfur_status_string(status));
        return false;
    }
    bench_apply_sulfur_diag(backend->math, timing);
    return true;
}

static void nearest_verify(void *raw, bench_backend_id kind, void *pointer,
                           bench_verify_info *result)
{
    (void)kind;
    const nearest_bench *bench = raw;
    const nearest_backend *backend = pointer;
    const uint64_t checked = bench->query_count <= 4096U ? bench->query_count : 4096U;
    bool good = true;
    double max_error = 0.0;
    for (uint64_t sample = 0U; sample < checked; ++sample) {
        const uint64_t i = checked == bench->query_count ? sample :
                           sample * bench->query_count / checked;
        nearest_backend reference = {.bench = bench};
        sulfur_nearest_hitd expected_d = {0};
        sulfur_nearest_hitf expected_f = {0};
        reference.hits = bench->wide ? (void *)&expected_d : (void *)&expected_f;
        nearest_bench one = *bench;
        one.query_count = 1U;
        if (bench->wide) {
            one.queries = (sulfur_vec3d *)bench->queries + i;
            reference.bench = &one;
            nearest_native_slice(&reference, 0U, 1U, 0U);
            const sulfur_nearest_hitd actual = ((const sulfur_nearest_hitd *)backend->hits)[i];
            const double error = fabs(actual.distance - expected_d.distance);
            if (error > max_error) max_error = error;
            if (actual.point_index != expected_d.point_index || error > 1.0e-8) {
                good = false;
            }
        } else {
            one.queries = (sulfur_vec3f *)bench->queries + i;
            reference.bench = &one;
            nearest_native_slice(&reference, 0U, 1U, 0U);
            const sulfur_nearest_hitf actual = ((const sulfur_nearest_hitf *)backend->hits)[i];
            const double error = fabs((double)actual.distance - expected_f.distance);
            if (error > max_error) max_error = error;
            if (actual.point_index != expected_f.point_index || error > 1.0e-4) {
                good = false;
            }
        }
    }
    result->passed = good;
    result->max_abs_err = max_error;
    snprintf(result->summary, sizeof(result->summary), "checked=%llu max_abs=%.2e",
             (unsigned long long)checked, max_error);
}

static void nearest_destroy(void *raw)
{
    nearest_bench *bench = raw;
    if (bench == NULL) {
        return;
    }
    free(bench->points); free(bench->queries);
    free(bench->gpu_points); free(bench->gpu_queries);
    free(bench);
}

const bench_descriptor *bench_nearest_descriptor(void)
{
    static const bench_descriptor descriptor = {
        .name = "nearest",
        .title = "Exact 3D Nearest-Neighbor Search",
        .discipline = "Computational Geometry",
        .size_summary = "small=1M, medium=16M, large=256M, extreme=1B candidates",
        .prepare = nearest_prepare,
        .init_backend = nearest_init_backend,
        .run_once = nearest_run_once,
        .verify = nearest_verify,
        .cleanup_backend = nearest_cleanup_backend,
        .destroy = nearest_destroy,
    };
    return &descriptor;
}
