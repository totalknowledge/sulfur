#include "benchmarks/benchmark.h"

#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "benchmarks/intersection/collision_fp32.inc"
#include "benchmarks/intersection/collision_fp64.inc"

typedef struct bench_gpu_box_f32 {
    float min[4];
    float max[4];
} bench_gpu_box_f32;

typedef struct bench_gpu_box_f64 {
    double min[4];
    double max[4];
} bench_gpu_box_f64;

typedef struct bench_collision_push {
    uint32_t box_count;
    uint32_t num_blocks;
    uint32_t pair_capacity;
    uint32_t mode;
} bench_collision_push;

typedef struct bench_sweep_f32 {
    float min_x;
    float max_x;
    float min_y;
    float max_y;
    float min_z;
    float max_z;
    uint32_t index;
} bench_sweep_f32;

typedef struct bench_sweep_f64 {
    double min_x;
    double max_x;
    double min_y;
    double max_y;
    double min_z;
    double max_z;
    uint32_t index;
} bench_sweep_f64;

typedef struct worker_pair_vec {
    sulfur_collision_pair *data;
    uint64_t count;
    uint64_t capacity;
    bool failed;
} worker_pair_vec;

typedef struct collision_bench {
    bench_config cfg;
    uint32_t box_count;
    uint32_t dist;
    uint32_t num_blocks;
    bool wide;
    void *boxes;
    void *gpu_boxes;
    uint64_t box_bytes;
    uint64_t gpu_box_bytes;
    uint64_t pair_capacity;
    uint64_t pair_bytes;
    sulfur_collision_pair *ref_pairs;
    uint64_t ref_count;
} collision_bench;

typedef struct collision_backend {
    const collision_bench *bench;
    sulfur_collision_pair *pairs;
    uint64_t pair_count;
    void *sorted_boxes;
    uint32_t *block_sums_host;
    bench_thread_pool *pool;
    worker_pair_vec *worker_vecs;
    uint32_t worker_count;
    raw_vk_context *raw;
    raw_vk_buffer *raw_boxes;
    raw_vk_buffer *raw_counts;
    raw_vk_buffer *raw_offsets;
    raw_vk_buffer *raw_blocks;
    raw_vk_buffer *raw_pairs;
    raw_vk_pipeline *raw_pipeline;
    sulfur_bench_compute *compute;
    sulfur_buffer *compute_boxes;
    sulfur_buffer *compute_counts;
    sulfur_buffer *compute_offsets;
    sulfur_buffer *compute_blocks;
    sulfur_buffer *compute_pairs;
    sulfur_bench_pipeline compute_pipeline;
    sulfur_math_context *math;
} collision_backend;

static const char *collision_dist_name(uint32_t dist)
{
    if (dist == 0U) {
        return "sparse";
    }
    if (dist == 1U) {
        return "dense";
    }
    return "clustered";
}

static int bench_cmp_sweep_f32(const void *lhs, const void *rhs)
{
    const bench_sweep_f32 *a = lhs;
    const bench_sweep_f32 *b = rhs;
    if (a->min_x < b->min_x) {
        return -1;
    }
    if (a->min_x > b->min_x) {
        return 1;
    }
    if (a->index < b->index) {
        return -1;
    }
    if (a->index > b->index) {
        return 1;
    }
    return 0;
}

static int bench_cmp_sweep_f64(const void *lhs, const void *rhs)
{
    const bench_sweep_f64 *a = lhs;
    const bench_sweep_f64 *b = rhs;
    if (a->min_x < b->min_x) {
        return -1;
    }
    if (a->min_x > b->min_x) {
        return 1;
    }
    if (a->index < b->index) {
        return -1;
    }
    if (a->index > b->index) {
        return 1;
    }
    return 0;
}

static int bench_cmp_pairs(const void *lhs, const void *rhs)
{
    const sulfur_collision_pair *a = lhs;
    const sulfur_collision_pair *b = rhs;
    if (a->a != b->a) {
        return a->a < b->a ? -1 : 1;
    }
    if (a->b != b->b) {
        return a->b < b->b ? -1 : 1;
    }
    return 0;
}

static bool worker_vec_push(worker_pair_vec *vec, uint32_t a, uint32_t b)
{
    if (vec->failed) {
        return false;
    }
    if (vec->count >= vec->capacity) {
        const uint64_t next = vec->capacity == 0U ? 1024U : vec->capacity * 2U;
        if (next > SIZE_MAX / sizeof(*vec->data)) {
            vec->failed = true;
            return false;
        }
        sulfur_collision_pair *grown = realloc(vec->data, (size_t)(next * sizeof(*grown)));
        if (grown == NULL) {
            vec->failed = true;
            return false;
        }
        vec->data = grown;
        vec->capacity = next;
    }
    vec->data[vec->count++] = a < b ? (sulfur_collision_pair){a, b}
                                    : (sulfur_collision_pair){b, a};
    return true;
}

static bool collision_sweep_single(bool wide, const void *boxes, uint32_t box_count,
                                   void *sorted_scratch,
                                   sulfur_collision_pair **out_pairs, uint64_t *out_cap,
                                   uint64_t *out_count)
{
    *out_count = 0U;
    if (box_count < 2U) {
        return true;
    }
    worker_pair_vec vec = {
        .data = *out_pairs,
        .count = 0U,
        .capacity = *out_cap,
        .failed = false,
    };
    if (wide) {
        bench_sweep_f64 *sorted = sorted_scratch;
        const sulfur_aabbd *src = boxes;
        for (uint32_t i = 0U; i < box_count; ++i) {
            sorted[i] = (bench_sweep_f64){
                .min_x = src[i].min.x, .max_x = src[i].max.x,
                .min_y = src[i].min.y, .max_y = src[i].max.y,
                .min_z = src[i].min.z, .max_z = src[i].max.z,
                .index = i,
            };
        }
        qsort(sorted, box_count, sizeof(*sorted), bench_cmp_sweep_f64);
        for (uint32_t i = 0U; i < box_count; ++i) {
            const double max_x = sorted[i].max_x;
            const double min_y = sorted[i].min_y;
            const double max_y = sorted[i].max_y;
            const double min_z = sorted[i].min_z;
            const double max_z = sorted[i].max_z;
            const uint32_t idx_i = sorted[i].index;
            for (uint32_t j = i + 1U; j < box_count && sorted[j].min_x <= max_x; ++j) {
                if (min_y <= sorted[j].max_y && max_y >= sorted[j].min_y &&
                    min_z <= sorted[j].max_z && max_z >= sorted[j].min_z) {
                    if (!worker_vec_push(&vec, idx_i, sorted[j].index)) {
                        *out_pairs = vec.data;
                        *out_cap = vec.capacity;
                        return false;
                    }
                }
            }
        }
    } else {
        bench_sweep_f32 *sorted = sorted_scratch;
        const sulfur_aabbf *src = boxes;
        for (uint32_t i = 0U; i < box_count; ++i) {
            sorted[i] = (bench_sweep_f32){
                .min_x = src[i].min.x, .max_x = src[i].max.x,
                .min_y = src[i].min.y, .max_y = src[i].max.y,
                .min_z = src[i].min.z, .max_z = src[i].max.z,
                .index = i,
            };
        }
        qsort(sorted, box_count, sizeof(*sorted), bench_cmp_sweep_f32);
        for (uint32_t i = 0U; i < box_count; ++i) {
            const float max_x = sorted[i].max_x;
            const float min_y = sorted[i].min_y;
            const float max_y = sorted[i].max_y;
            const float min_z = sorted[i].min_z;
            const float max_z = sorted[i].max_z;
            const uint32_t idx_i = sorted[i].index;
            for (uint32_t j = i + 1U; j < box_count && sorted[j].min_x <= max_x; ++j) {
                if (min_y <= sorted[j].max_y && max_y >= sorted[j].min_y &&
                    min_z <= sorted[j].max_z && max_z >= sorted[j].min_z) {
                    if (!worker_vec_push(&vec, idx_i, sorted[j].index)) {
                        *out_pairs = vec.data;
                        *out_cap = vec.capacity;
                        return false;
                    }
                }
            }
        }
    }
    if (vec.count > 1U) {
        qsort(vec.data, (size_t)vec.count, sizeof(*vec.data), bench_cmp_pairs);
    }
    *out_pairs = vec.data;
    *out_cap = vec.capacity;
    *out_count = vec.count;
    return true;
}

static void collision_multi_slice(void *argument, uint64_t begin, uint64_t end, uint32_t worker)
{
    collision_backend *backend = argument;
    const collision_bench *bench = backend->bench;
    worker_pair_vec *vec = &backend->worker_vecs[worker];
    if (bench->wide) {
        const bench_sweep_f64 *sorted = backend->sorted_boxes;
        for (uint64_t i = begin; i < end; ++i) {
            const double max_x = sorted[i].max_x;
            const double min_y = sorted[i].min_y;
            const double max_y = sorted[i].max_y;
            const double min_z = sorted[i].min_z;
            const double max_z = sorted[i].max_z;
            const uint32_t idx_i = sorted[i].index;
            for (uint32_t j = (uint32_t)i + 1U; j < bench->box_count && sorted[j].min_x <= max_x; ++j) {
                if (min_y <= sorted[j].max_y && max_y >= sorted[j].min_y &&
                    min_z <= sorted[j].max_z && max_z >= sorted[j].min_z) {
                    if (!worker_vec_push(vec, idx_i, sorted[j].index)) {
                        return;
                    }
                }
            }
        }
    } else {
        const bench_sweep_f32 *sorted = backend->sorted_boxes;
        for (uint64_t i = begin; i < end; ++i) {
            const float max_x = sorted[i].max_x;
            const float min_y = sorted[i].min_y;
            const float max_y = sorted[i].max_y;
            const float min_z = sorted[i].min_z;
            const float max_z = sorted[i].max_z;
            const uint32_t idx_i = sorted[i].index;
            for (uint32_t j = (uint32_t)i + 1U; j < bench->box_count && sorted[j].min_x <= max_x; ++j) {
                if (min_y <= sorted[j].max_y && max_y >= sorted[j].min_y &&
                    min_z <= sorted[j].max_z && max_z >= sorted[j].min_z) {
                    if (!worker_vec_push(vec, idx_i, sorted[j].index)) {
                        return;
                    }
                }
            }
        }
    }
}

static bool collision_prepare(const bench_config *cfg, void **raw, bench_workload_info *info,
                              char *error, size_t error_size)
{
    static const uint32_t counts[4] = {256U, 1024U, 4096U, 16384U};
    const uint32_t box_count = cfg->collision_objects != 0U ? cfg->collision_objects
                                                            : counts[cfg->size];
    const uint32_t dist = cfg->collision_dist <= 2U ? cfg->collision_dist : 2U;
    const bool wide = cfg->precision == BENCH_PREC_FP64;
    const uint64_t box_size = wide ? sizeof(sulfur_aabbd) : sizeof(sulfur_aabbf);
    const uint64_t gpu_box_size = wide ? sizeof(bench_gpu_box_f64) : sizeof(bench_gpu_box_f32);
    uint64_t box_bytes = 0U;
    uint64_t gpu_box_bytes = 0U;
    if (box_count == 0U ||
        !bench_mul_u64(box_count, box_size, &box_bytes) ||
        !bench_mul_u64(box_count, gpu_box_size, &gpu_box_bytes) ||
        box_bytes > SIZE_MAX || gpu_box_bytes > SIZE_MAX) {
        snprintf(error, error_size, "collision workload size invalid or overflow");
        return false;
    }

    collision_bench *bench = calloc(1U, sizeof(*bench));
    if (bench == NULL) {
        return false;
    }
    *bench = (collision_bench){
        .cfg = *cfg,
        .box_count = box_count,
        .dist = dist,
        .num_blocks = (box_count - 1U) / 128U + 1U,
        .wide = wide,
        .box_bytes = box_bytes,
        .gpu_box_bytes = gpu_box_bytes,
    };
    bench->boxes = malloc((size_t)box_bytes);
    bench->gpu_boxes = malloc((size_t)gpu_box_bytes);
    if (bench->boxes == NULL || bench->gpu_boxes == NULL) {
        free(bench->boxes);
        free(bench->gpu_boxes);
        free(bench);
        snprintf(error, error_size, "collision host allocation failed");
        return false;
    }

    uint64_t rng = cfg->seed ^ 0x434F4C4C4953494FULL;
    const double domain = cbrt((double)box_count);
    uint32_t cluster_count = box_count / 32U;
    if (cluster_count < 4U) {
        cluster_count = 4U;
    }
    if (cluster_count > 64U) {
        cluster_count = 64U;
    }
    double clusters[64][3];
    const double cluster_domain = domain * 3.0;
    for (uint32_t c = 0U; c < cluster_count; ++c) {
        clusters[c][0] = bench_rand_unit(&rng) * cluster_domain;
        clusters[c][1] = bench_rand_unit(&rng) * cluster_domain;
        clusters[c][2] = bench_rand_unit(&rng) * cluster_domain;
    }
    const double cluster_radius = 0.5 * cbrt((double)box_count / (double)cluster_count);

    for (uint32_t i = 0U; i < box_count; ++i) {
        double cx = 0.0;
        double cy = 0.0;
        double cz = 0.0;
        double hx = 0.0;
        double hy = 0.0;
        double hz = 0.0;
        if (dist == 0U) {
            cx = bench_rand_unit(&rng) * domain;
            cy = bench_rand_unit(&rng) * domain;
            cz = bench_rand_unit(&rng) * domain;
            hx = 0.22 + bench_rand_unit(&rng) * 0.20;
            hy = 0.22 + bench_rand_unit(&rng) * 0.20;
            hz = 0.22 + bench_rand_unit(&rng) * 0.20;
        } else if (dist == 1U) {
            cx = bench_rand_unit(&rng) * domain;
            cy = bench_rand_unit(&rng) * domain;
            cz = bench_rand_unit(&rng) * domain;
            hx = 0.85 + bench_rand_unit(&rng) * 0.60;
            hy = 0.85 + bench_rand_unit(&rng) * 0.60;
            hz = 0.85 + bench_rand_unit(&rng) * 0.60;
        } else {
            const uint32_t c = i % cluster_count;
            cx = clusters[c][0] + (bench_rand_unit(&rng) * 2.0 - 1.0) * cluster_radius;
            cy = clusters[c][1] + (bench_rand_unit(&rng) * 2.0 - 1.0) * cluster_radius;
            cz = clusters[c][2] + (bench_rand_unit(&rng) * 2.0 - 1.0) * cluster_radius;
            hx = 0.60 + bench_rand_unit(&rng) * 0.40;
            hy = 0.60 + bench_rand_unit(&rng) * 0.40;
            hz = 0.60 + bench_rand_unit(&rng) * 0.40;
        }
        const double min_x = cx - hx;
        const double min_y = cy - hy;
        const double min_z = cz - hz;
        const double max_x = cx + hx;
        const double max_y = cy + hy;
        const double max_z = cz + hz;
        if (wide) {
            ((sulfur_aabbd *)bench->boxes)[i] = (sulfur_aabbd){
                .min = {min_x, min_y, min_z},
                .max = {max_x, max_y, max_z},
            };
            ((bench_gpu_box_f64 *)bench->gpu_boxes)[i] = (bench_gpu_box_f64){
                .min = {min_x, min_y, min_z, 0.0},
                .max = {max_x, max_y, max_z, 0.0},
            };
        } else {
            const float fx0 = (float)min_x;
            const float fy0 = (float)min_y;
            const float fz0 = (float)min_z;
            const float fx1 = (float)max_x;
            const float fy1 = (float)max_y;
            const float fz1 = (float)max_z;
            ((sulfur_aabbf *)bench->boxes)[i] = (sulfur_aabbf){
                .min = {fx0, fy0, fz0},
                .max = {fx1, fy1, fz1},
            };
            ((bench_gpu_box_f32 *)bench->gpu_boxes)[i] = (bench_gpu_box_f32){
                .min = {fx0, fy0, fz0, 0.0f},
                .max = {fx1, fy1, fz1, 0.0f},
            };
        }
    }

    const size_t sweep_elem = wide ? sizeof(bench_sweep_f64) : sizeof(bench_sweep_f32);
    void *scratch = malloc((size_t)box_count * sweep_elem);
    if (scratch == NULL) {
        free(bench->boxes);
        free(bench->gpu_boxes);
        free(bench);
        snprintf(error, error_size, "collision reference scratch allocation failed");
        return false;
    }
    uint64_t ref_cap = 0U;
    const bool ref_ok = collision_sweep_single(wide, bench->boxes, box_count, scratch,
                                               &bench->ref_pairs, &ref_cap, &bench->ref_count);
    free(scratch);
    if (!ref_ok) {
        free(bench->ref_pairs);
        free(bench->boxes);
        free(bench->gpu_boxes);
        free(bench);
        snprintf(error, error_size, "collision reference computation failed");
        return false;
    }

    bench->pair_capacity = bench->ref_count > 0U ? bench->ref_count : 1U;
    if (!bench_mul_u64(bench->pair_capacity, sizeof(sulfur_collision_pair), &bench->pair_bytes) ||
        bench->pair_bytes > SIZE_MAX) {
        free(bench->ref_pairs);
        free(bench->boxes);
        free(bench->gpu_boxes);
        free(bench);
        snprintf(error, error_size, "collision pair buffer overflow");
        return false;
    }

    snprintf(info->description, sizeof(info->description), "%u boxes (%s, %llu pairs)",
             box_count, collision_dist_name(dist), (unsigned long long)bench->ref_count);
    snprintf(info->precision_label, sizeof(info->precision_label), "%s", wide ? "FP64" : "FP32");
    info->primary_work = (double)box_count * (double)(box_count > 0U ? box_count - 1U : 0U) *
                         0.5 / 1.0e6;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "MPair/s");
    info->secondary_work = (double)box_count / 1.0e6;
    snprintf(info->secondary_unit, sizeof(info->secondary_unit), "MBox/s");
    info->input_host_bytes = box_bytes;
    info->output_host_bytes = bench->ref_count * sizeof(sulfur_collision_pair);
    *raw = bench;
    return true;
}

static void collision_cleanup_backend(void *raw, bench_backend_id kind, void *pointer)
{
    (void)raw;
    (void)kind;
    collision_backend *backend = pointer;
    if (backend == NULL) {
        return;
    }
    if (backend->raw != NULL) {
        raw_vk_pipeline_destroy(backend->raw, backend->raw_pipeline);
        raw_vk_buffer_destroy(backend->raw, backend->raw_boxes);
        raw_vk_buffer_destroy(backend->raw, backend->raw_counts);
        raw_vk_buffer_destroy(backend->raw, backend->raw_offsets);
        raw_vk_buffer_destroy(backend->raw, backend->raw_blocks);
        raw_vk_buffer_destroy(backend->raw, backend->raw_pairs);
        raw_vk_destroy(backend->raw);
    }
    if (backend->compute != NULL) {
        sulfur_bench_pipeline_destroy(&backend->compute_pipeline);
        sulfur_buffer_destroy(backend->compute_boxes);
        sulfur_buffer_destroy(backend->compute_counts);
        sulfur_buffer_destroy(backend->compute_offsets);
        sulfur_buffer_destroy(backend->compute_blocks);
        sulfur_buffer_destroy(backend->compute_pairs);
        sulfur_bench_compute_destroy(backend->compute);
    }
    if (backend->worker_vecs != NULL) {
        for (uint32_t i = 0U; i < backend->worker_count; ++i) {
            free(backend->worker_vecs[i].data);
        }
        free(backend->worker_vecs);
    }
    bench_pool_destroy(backend->pool);
    sulfur_math_context_destroy(backend->math);
    free(backend->block_sums_host);
    free(backend->sorted_boxes);
    free(backend->pairs);
    free(backend);
}

static bool collision_init_backend(void *raw, bench_backend_id kind, void **pointer,
                                   bench_init_info *init, char *reason, size_t reason_size)
{
    const collision_bench *bench = raw;
    collision_backend *backend = calloc(1U, sizeof(*backend));
    if (backend == NULL) {
        return false;
    }
    backend->bench = bench;
    backend->pairs = malloc((size_t)bench->pair_bytes);
    if (backend->pairs == NULL) {
        collision_cleanup_backend(raw, kind, backend);
        snprintf(reason, reason_size, "output pair allocation failed");
        return false;
    }
    init->host_bytes = bench->pair_bytes;

    if (kind == BENCH_BACKEND_NATIVE_SINGLE || kind == BENCH_BACKEND_NATIVE_MULTI) {
        const size_t sweep_elem = bench->wide ? sizeof(bench_sweep_f64) : sizeof(bench_sweep_f32);
        backend->sorted_boxes = malloc((size_t)bench->box_count * sweep_elem);
        if (backend->sorted_boxes == NULL) {
            collision_cleanup_backend(raw, kind, backend);
            snprintf(reason, reason_size, "sweep buffer allocation failed");
            return false;
        }
        init->host_bytes += (uint64_t)bench->box_count * sweep_elem;
        if (kind == BENCH_BACKEND_NATIVE_MULTI) {
            backend->pool = bench_pool_create(bench->cfg.threads);
            if (backend->pool == NULL) {
                collision_cleanup_backend(raw, kind, backend);
                snprintf(reason, reason_size, "thread pool failed");
                return false;
            }
            backend->worker_count = bench_pool_size(backend->pool);
            backend->worker_vecs = calloc(backend->worker_count, sizeof(*backend->worker_vecs));
            if (backend->worker_vecs == NULL) {
                collision_cleanup_backend(raw, kind, backend);
                snprintf(reason, reason_size, "worker vector allocation failed");
                return false;
            }
        }
    } else if (kind == BENCH_BACKEND_RAW_VULKAN || kind == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (bench->box_count > 92682U || bench->pair_capacity > UINT32_MAX) {
            collision_cleanup_backend(raw, kind, backend);
            snprintf(reason, reason_size, "box or pair count exceeds shader 32-bit limit");
            return false;
        }
        const uint64_t count_bytes = (uint64_t)bench->box_count * sizeof(uint32_t);
        const uint64_t offset_bytes = (uint64_t)bench->box_count * sizeof(uint32_t);
        const uint64_t block_bytes = ((uint64_t)bench->num_blocks + 1U) * sizeof(uint32_t);
        backend->block_sums_host = malloc((size_t)block_bytes);
        if (backend->block_sums_host == NULL) {
            collision_cleanup_backend(raw, kind, backend);
            snprintf(reason, reason_size, "block sum host allocation failed");
            return false;
        }
        const void *spirv = bench->wide ? (const void *)bench_collision_fp64_spirv
                                        : (const void *)bench_collision_fp32_spirv;
        const size_t spirv_size = bench->wide ? sizeof(bench_collision_fp64_spirv)
                                              : sizeof(bench_collision_fp32_spirv);
        if (kind == BENCH_BACKEND_RAW_VULKAN) {
            raw_vk_device_info dinfo;
            if (!raw_vk_create(bench->cfg.gpu_index, bench->wide, &backend->raw,
                               &dinfo, reason, reason_size)) {
                collision_cleanup_backend(raw, kind, backend);
                return false;
            }
            snprintf(init->device_label, sizeof(init->device_label), "%.*s",
                     (int)(sizeof(init->device_label) - 1U), dinfo.name);
            if (bench->num_blocks > dinfo.max_workgroups[0] ||
                bench->gpu_box_bytes > dinfo.max_storage_range ||
                count_bytes > dinfo.max_storage_range ||
                block_bytes > dinfo.max_storage_range ||
                bench->pair_bytes > dinfo.max_storage_range ||
                !raw_vk_buffer_create(backend->raw, bench->gpu_box_bytes, true,
                                      &backend->raw_boxes) ||
                !raw_vk_buffer_create(backend->raw, count_bytes, true,
                                      &backend->raw_counts) ||
                !raw_vk_buffer_create(backend->raw, offset_bytes, true,
                                      &backend->raw_offsets) ||
                !raw_vk_buffer_create(backend->raw, block_bytes, true,
                                      &backend->raw_blocks) ||
                !raw_vk_buffer_create(backend->raw, bench->pair_bytes, true,
                                      &backend->raw_pairs) ||
                !raw_vk_pipeline_create(backend->raw, spirv, spirv_size, 5U,
                                        sizeof(bench_collision_push), &backend->raw_pipeline)) {
                collision_cleanup_backend(raw, kind, backend);
                snprintf(reason, reason_size, "raw Vulkan setup or buffer range unsupported");
                return false;
            }
        } else {
            sulfur_device_information dinfo;
            if (!sulfur_bench_compute_create(bench->cfg.gpu_index, bench->wide,
                                             &backend->compute, &dinfo, reason, reason_size)) {
                collision_cleanup_backend(raw, kind, backend);
                return false;
            }
            snprintf(init->device_label, sizeof(init->device_label), "%.*s",
                     (int)(sizeof(init->device_label) - 1U), dinfo.name);
            const sulfur_compute_binding_description bindings[5] = {
                {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
                {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
                {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
                {.binding = 3U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
                {.binding = 4U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
            };
            const uint32_t local[3] = {128U, 1U, 1U};
            const uint32_t shared_bytes = bench->wide ? (128U * 64U + 128U * 4U + 4U)
                                                      : (128U * 32U + 128U * 4U + 4U);
            if (bench->num_blocks > dinfo.limits.max_workgroup_count[0] ||
                bench->gpu_box_bytes > dinfo.limits.max_storage_buffer_range ||
                count_bytes > dinfo.limits.max_storage_buffer_range ||
                block_bytes > dinfo.limits.max_storage_buffer_range ||
                bench->pair_bytes > dinfo.limits.max_storage_buffer_range ||
                !sulfur_bench_buffer_create(backend->compute, bench->gpu_box_bytes,
                                            &backend->compute_boxes) ||
                !sulfur_bench_buffer_create(backend->compute, count_bytes,
                                            &backend->compute_counts) ||
                !sulfur_bench_buffer_create(backend->compute, offset_bytes,
                                            &backend->compute_offsets) ||
                !sulfur_bench_buffer_create(backend->compute, block_bytes,
                                            &backend->compute_blocks) ||
                !sulfur_bench_buffer_create(backend->compute, bench->pair_bytes,
                                            &backend->compute_pairs) ||
                !sulfur_bench_pipeline_create(backend->compute, spirv, spirv_size,
                                              bindings, 5U, sizeof(bench_collision_push),
                                              local, shared_bytes, bench->wide,
                                              &backend->compute_pipeline)) {
                collision_cleanup_backend(raw, kind, backend);
                snprintf(reason, reason_size, "Sulfur Compute setup or buffer range unsupported");
                return false;
            }
        }
        init->device_bytes = bench->gpu_box_bytes + count_bytes + offset_bytes +
                             block_bytes + bench->pair_bytes;
    } else if (kind == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&backend->math) != SULFUR_STATUS_SUCCESS) {
            collision_cleanup_backend(raw, kind, backend);
            snprintf(reason, reason_size, "Math context creation failed");
            return false;
        }
    }
    *pointer = backend;
    return true;
}

static bool collision_run_once(void *raw, bench_backend_id kind, void *pointer,
                               bench_run_timing *timing, char *error, size_t error_size)
{
    const collision_bench *bench = raw;
    collision_backend *backend = pointer;
    const double started = bench_now_seconds();

    if (kind == BENCH_BACKEND_NATIVE_SINGLE) {
        uint64_t cap = bench->pair_capacity;
        const bool ok = collision_sweep_single(bench->wide, bench->boxes, bench->box_count,
                                               backend->sorted_boxes, &backend->pairs,
                                               &cap, &backend->pair_count);
        timing->total_s = bench_now_seconds() - started;
        timing->compute_host_s = timing->total_s;
        if (!ok) {
            snprintf(error, error_size, "native single-threaded sweep failed");
            return false;
        }
        return true;
    }

    if (kind == BENCH_BACKEND_NATIVE_MULTI) {
        if (bench->box_count < 2U) {
            backend->pair_count = 0U;
            timing->total_s = bench_now_seconds() - started;
            timing->compute_host_s = timing->total_s;
            return true;
        }
        if (bench->wide) {
            bench_sweep_f64 *sorted = backend->sorted_boxes;
            const sulfur_aabbd *src = bench->boxes;
            for (uint32_t i = 0U; i < bench->box_count; ++i) {
                sorted[i] = (bench_sweep_f64){
                    .min_x = src[i].min.x, .max_x = src[i].max.x,
                    .min_y = src[i].min.y, .max_y = src[i].max.y,
                    .min_z = src[i].min.z, .max_z = src[i].max.z,
                    .index = i,
                };
            }
            qsort(sorted, bench->box_count, sizeof(*sorted), bench_cmp_sweep_f64);
        } else {
            bench_sweep_f32 *sorted = backend->sorted_boxes;
            const sulfur_aabbf *src = bench->boxes;
            for (uint32_t i = 0U; i < bench->box_count; ++i) {
                sorted[i] = (bench_sweep_f32){
                    .min_x = src[i].min.x, .max_x = src[i].max.x,
                    .min_y = src[i].min.y, .max_y = src[i].max.y,
                    .min_z = src[i].min.z, .max_z = src[i].max.z,
                    .index = i,
                };
            }
            qsort(sorted, bench->box_count, sizeof(*sorted), bench_cmp_sweep_f32);
        }
        for (uint32_t w = 0U; w < backend->worker_count; ++w) {
            backend->worker_vecs[w].count = 0U;
            backend->worker_vecs[w].failed = false;
        }
        bench_pool_parallel_for(backend->pool, bench->box_count, collision_multi_slice, backend);
        uint64_t total = 0U;
        for (uint32_t w = 0U; w < backend->worker_count; ++w) {
            if (backend->worker_vecs[w].failed) {
                snprintf(error, error_size, "native multi-threaded allocation failed");
                return false;
            }
            total += backend->worker_vecs[w].count;
        }
        uint64_t offset = 0U;
        for (uint32_t w = 0U; w < backend->worker_count; ++w) {
            const uint64_t n = backend->worker_vecs[w].count;
            if (n > 0U && offset + n <= bench->pair_capacity) {
                memcpy(backend->pairs + offset, backend->worker_vecs[w].data,
                       (size_t)(n * sizeof(*backend->pairs)));
            }
            offset += n;
        }
        if (total > 1U && total <= bench->pair_capacity) {
            qsort(backend->pairs, (size_t)total, sizeof(*backend->pairs), bench_cmp_pairs);
        }
        backend->pair_count = total;
        timing->total_s = bench_now_seconds() - started;
        timing->compute_host_s = timing->total_s;
        return true;
    }

    if (kind == BENCH_BACKEND_RAW_VULKAN || kind == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (bench->box_count < 2U) {
            backend->pair_count = 0U;
            timing->total_s = bench_now_seconds() - started;
            return true;
        }
        const uint64_t count_bytes = (uint64_t)bench->box_count * sizeof(uint32_t);
        const uint64_t offset_bytes = (uint64_t)bench->box_count * sizeof(uint32_t);
        const uint64_t block_bytes = ((uint64_t)bench->num_blocks + 1U) * sizeof(uint32_t);
        const uint32_t cap_u32 = (uint32_t)bench->pair_capacity;
        const bench_collision_push pushes[4] = {
            {bench->box_count, bench->num_blocks, cap_u32, 0U},
            {bench->box_count, bench->num_blocks, cap_u32, 1U},
            {bench->box_count, bench->num_blocks, cap_u32, 2U},
            {bench->box_count, bench->num_blocks, cap_u32, 3U},
        };
        bool ok = false;
        if (kind == BENCH_BACKEND_RAW_VULKAN) {
            raw_vk_buffer *bufs[5] = {
                backend->raw_boxes, backend->raw_counts, backend->raw_offsets,
                backend->raw_blocks, backend->raw_pairs,
            };
            const raw_vk_dispatch_step steps[4] = {
                {backend->raw_pipeline, bufs, 5U, &pushes[0], sizeof(pushes[0]), {bench->num_blocks, 1U, 1U}},
                {backend->raw_pipeline, bufs, 5U, &pushes[1], sizeof(pushes[1]), {bench->num_blocks, 1U, 1U}},
                {backend->raw_pipeline, bufs, 5U, &pushes[2], sizeof(pushes[2]), {1U, 1U, 1U}},
                {backend->raw_pipeline, bufs, 5U, &pushes[3], sizeof(pushes[3]), {bench->num_blocks, 1U, 1U}},
            };
            ok = raw_vk_upload(backend->raw, backend->raw_boxes, bench->gpu_boxes,
                               bench->gpu_box_bytes, &timing->upload_s) &&
                 raw_vk_execute_steps(backend->raw, steps, 4U,
                                      &timing->compute_host_s, &timing->compute_device_s) &&
                 raw_vk_readback(backend->raw, backend->raw_blocks, backend->block_sums_host,
                                 block_bytes, &timing->readback_s);
            timing->has_device_time = raw_vk_info(backend->raw)->supports_timestamps;
            if (ok) {
                backend->pair_count = backend->block_sums_host[bench->num_blocks];
                const uint64_t to_read = backend->pair_count < bench->pair_capacity
                    ? backend->pair_count : bench->pair_capacity;
                if (to_read > 0U) {
                    ok = raw_vk_readback(backend->raw, backend->raw_pairs, backend->pairs,
                                         to_read * sizeof(sulfur_collision_pair),
                                         &timing->readback_s);
                }
            }
        } else {
            sulfur_buffer *bufs[5] = {
                backend->compute_boxes, backend->compute_counts, backend->compute_offsets,
                backend->compute_blocks, backend->compute_pairs,
            };
            const uint64_t sizes[5] = {
                bench->gpu_box_bytes, count_bytes, offset_bytes, block_bytes, bench->pair_bytes,
            };
            const sulfur_bench_step steps[4] = {
                {&backend->compute_pipeline, bufs, sizes, 5U, &pushes[0], sizeof(pushes[0]), {bench->num_blocks, 1U, 1U}},
                {&backend->compute_pipeline, bufs, sizes, 5U, &pushes[1], sizeof(pushes[1]), {bench->num_blocks, 1U, 1U}},
                {&backend->compute_pipeline, bufs, sizes, 5U, &pushes[2], sizeof(pushes[2]), {1U, 1U, 1U}},
                {&backend->compute_pipeline, bufs, sizes, 5U, &pushes[3], sizeof(pushes[3]), {bench->num_blocks, 1U, 1U}},
            };
            ok = sulfur_bench_upload(backend->compute, backend->compute_boxes, bench->gpu_boxes,
                                     bench->gpu_box_bytes, &timing->upload_s) &&
                 sulfur_bench_execute_steps(steps, 4U, &timing->compute_host_s,
                                            &timing->compute_device_s,
                                            &timing->has_device_time) &&
                 sulfur_bench_readback(backend->compute, backend->compute_blocks,
                                       backend->block_sums_host, block_bytes, &timing->readback_s);
            if (ok) {
                backend->pair_count = backend->block_sums_host[bench->num_blocks];
                const uint64_t to_read = backend->pair_count < bench->pair_capacity
                    ? backend->pair_count : bench->pair_capacity;
                if (to_read > 0U) {
                    ok = sulfur_bench_readback(backend->compute, backend->compute_pairs,
                                               backend->pairs,
                                               to_read * sizeof(sulfur_collision_pair),
                                               &timing->readback_s);
                }
            }
        }
        if (!ok) {
            snprintf(error, error_size, "collision GPU execution failed");
            return false;
        }
        timing->total_s = bench_now_seconds() - started;
        return true;
    }

    const sulfur_status status = bench->wide
        ? sulfur_aabb_detect_collisions_f64(backend->math, bench->boxes, bench->box_count,
                                            backend->pairs, bench->pair_capacity,
                                            &backend->pair_count)
        : sulfur_aabb_detect_collisions_f32(backend->math, bench->boxes, bench->box_count,
                                            backend->pairs, bench->pair_capacity,
                                            &backend->pair_count);
    timing->total_s = bench_now_seconds() - started;
    timing->compute_host_s = timing->total_s;
    if (status != SULFUR_STATUS_SUCCESS) {
        snprintf(error, error_size, "Sulfur collision detection: %s",
                 sulfur_status_string(status));
        return false;
    }
    bench_apply_sulfur_diag(backend->math, timing);
    return true;
}

static void collision_verify(void *raw, bench_backend_id kind, void *pointer,
                             bench_verify_info *result)
{
    (void)kind;
    const collision_bench *bench = raw;
    const collision_backend *backend = pointer;
    if (backend->pair_count != bench->ref_count) {
        result->passed = false;
        result->max_abs_err = fabs((double)backend->pair_count - (double)bench->ref_count);
        snprintf(result->summary, sizeof(result->summary),
                 "count mismatch: got=%llu expected=%llu",
                 (unsigned long long)backend->pair_count,
                 (unsigned long long)bench->ref_count);
        return;
    }
    for (uint64_t i = 0U; i < bench->ref_count; ++i) {
        if (backend->pairs[i].a != bench->ref_pairs[i].a ||
            backend->pairs[i].b != bench->ref_pairs[i].b) {
            result->passed = false;
            result->max_abs_err = 1.0;
            snprintf(result->summary, sizeof(result->summary),
                     "pair[%llu] mismatch: got=(%u,%u) expected=(%u,%u)",
                     (unsigned long long)i,
                     backend->pairs[i].a, backend->pairs[i].b,
                     bench->ref_pairs[i].a, bench->ref_pairs[i].b);
            return;
        }
    }
    result->passed = true;
    result->max_abs_err = 0.0;
    result->max_rel_err = 0.0;
    snprintf(result->summary, sizeof(result->summary), "exact match pairs=%llu",
             (unsigned long long)bench->ref_count);
}

static void collision_destroy(void *raw)
{
    collision_bench *bench = raw;
    if (bench == NULL) {
        return;
    }
    free(bench->ref_pairs);
    free(bench->boxes);
    free(bench->gpu_boxes);
    free(bench);
}

const bench_descriptor *bench_collision_descriptor(void)
{
    static const bench_descriptor descriptor = {
        .name = "collision",
        .title = "3D AABB Broad-Phase Collision Detection",
        .discipline = "Computational Geometry",
        .size_summary = "small=256, medium=1024, large=4096, extreme=16384 boxes",
        .prepare = collision_prepare,
        .init_backend = collision_init_backend,
        .run_once = collision_run_once,
        .verify = collision_verify,
        .cleanup_backend = collision_cleanup_backend,
        .destroy = collision_destroy,
    };
    return &descriptor;
}
