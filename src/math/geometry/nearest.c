#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "src/math/geometry/nearest_fp32.inc"
#include "src/math/geometry/nearest_fp64.inc"

typedef struct nearest_gpu_f32 {
    float values[4];
} nearest_gpu_f32;

typedef struct nearest_gpu_f64 {
    double values[4];
} nearest_gpu_f64;

typedef struct nearest_gpu_hit_f64 {
    double distance;
    uint32_t point_index;
    uint32_t pad;
} nearest_gpu_hit_f64;

typedef struct nearest_state {
    uint32_t point_count;
} nearest_state;

static sulfur_status nearest_partition(void *user, uint64_t first, uint32_t count,
                                       void *push, uint32_t size, uint32_t workgroups[3])
{
    (void)first;
    if (user == NULL || push == NULL || size != 2U * sizeof(uint32_t)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t *params = push;
    params[0] = count;
    params[1] = ((const nearest_state *)user)->point_count;
    workgroups[0] = (count - 1U) / 256U + 1U;
    workgroups[1] = 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

typedef struct nearest_mt_args {
    bool wide;
    const void *points;
    uint32_t point_count;
    const void *queries;
    void *hits;
} nearest_mt_args;

static void nearest_native_range(const nearest_mt_args *a, uint64_t start, uint64_t end)
{
    if (a->wide) {
        const sulfur_vec3d *p = a->points;
        const sulfur_vec3d *q = a->queries;
        sulfur_nearest_hitd *destination = a->hits;
        for (uint64_t i = start; i < end; ++i) {
            double best = INFINITY;
            uint32_t best_index = UINT32_MAX;
            for (uint32_t j = 0U; j < a->point_count; ++j) {
                const double dx = q[i].x - p[j].x;
                const double dy = q[i].y - p[j].y;
                const double dz = q[i].z - p[j].z;
                const double squared = dx * dx + dy * dy + dz * dz;
                if (squared < best || (squared == best && j < best_index)) {
                    best = squared;
                    best_index = j;
                }
            }
            destination[i] = (sulfur_nearest_hitd){sqrt(best), best_index};
        }
    } else {
        const sulfur_vec3f *p = a->points;
        const sulfur_vec3f *q = a->queries;
        sulfur_nearest_hitf *destination = a->hits;
        for (uint64_t i = start; i < end; ++i) {
            double best = INFINITY;
            uint32_t best_index = UINT32_MAX;
            for (uint32_t j = 0U; j < a->point_count; ++j) {
                const double dx = (double)q[i].x - p[j].x;
                const double dy = (double)q[i].y - p[j].y;
                const double dz = (double)q[i].z - p[j].z;
                const double squared = dx * dx + dy * dy + dz * dz;
                if (squared < best || (squared == best && j < best_index)) {
                    best = squared;
                    best_index = j;
                }
            }
            destination[i] = (sulfur_nearest_hitf){(float)sqrt(best), best_index};
        }
    }
}

static void nearest_mt_fn(void *raw, uint64_t start, uint64_t end, uint32_t worker_index)
{
    (void)worker_index;
    nearest_native_range((const nearest_mt_args *)raw, start, end);
}

static sulfur_status nearest_batch(sulfur_math_context *context, bool wide,
                                   const void *points, uint32_t point_count,
                                   const void *queries, uint64_t query_count, void *hits)
{
    if (points == NULL || queries == NULL || hits == NULL ||
        point_count == 0U || query_count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t point_size = wide ? sizeof(sulfur_vec3d) : sizeof(sulfur_vec3f);
    const uint64_t hit_size = wide ? sizeof(sulfur_nearest_hitd) :
                                     sizeof(sulfur_nearest_hitf);
    const uint64_t gpu_point_size = wide ? sizeof(nearest_gpu_f64) :
                                           sizeof(nearest_gpu_f32);
    const uint64_t gpu_hit_size = wide ? sizeof(nearest_gpu_hit_f64) :
                                         sizeof(sulfur_nearest_hitf);
    uint64_t query_bytes = 0U;
    uint64_t point_bytes = 0U;
    uint64_t hit_bytes = 0U;
    if (!sulfur_math_mul_u64(query_count, point_size, &query_bytes) ||
        !sulfur_math_mul_u64(point_count, point_size, &point_bytes) ||
        !sulfur_math_mul_u64(query_count, hit_size, &hit_bytes) ||
        query_bytes > SIZE_MAX || point_bytes > SIZE_MAX || hit_bytes > SIZE_MAX ||
        sulfur_math_ranges_overlap(queries, query_bytes, hits, hit_bytes) ||
        sulfur_math_ranges_overlap(points, point_bytes, hits, hit_bytes)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (wide) {
        const sulfur_vec3d *p = points;
        const sulfur_vec3d *q = queries;
        for (uint32_t i = 0U; i < point_count; ++i) {
            if (!isfinite(p[i].x) || !isfinite(p[i].y) || !isfinite(p[i].z)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        for (uint64_t i = 0U; i < query_count; ++i) {
            if (!isfinite(q[i].x) || !isfinite(q[i].y) || !isfinite(q[i].z)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
    } else {
        const sulfur_vec3f *p = points;
        const sulfur_vec3f *q = queries;
        for (uint32_t i = 0U; i < point_count; ++i) {
            if (!isfinite(p[i].x) || !isfinite(p[i].y) || !isfinite(p[i].z)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        for (uint64_t i = 0U; i < query_count; ++i) {
            if (!isfinite(q[i].x) || !isfinite(q[i].y) || !isfinite(q[i].z)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
    }
    const double operation_started = sulfur_math_now();
    const double work_ops = (double)query_count * (double)point_count * 10.0;
    const uint64_t transfer = query_bytes <= UINT64_MAX - point_bytes &&
                              query_bytes + point_bytes <= UINT64_MAX - hit_bytes
        ? query_bytes + point_bytes + hit_bytes : UINT64_MAX;
    const uint64_t strat_key = sulfur_math_workload_key(
        SULFUR_MATH_CLASS_GEOMETRY, 2U, wide ? SULFUR_MATH_F64 : SULFUR_MATH_F32,
        query_count, point_count);
    const bool allow_multi = query_count > 1U;
    const bool allow_sched = context != NULL && !context->scheduler_unavailable &&
                             query_count <= SIZE_MAX / gpu_point_size &&
                             point_count <= SIZE_MAX / gpu_point_size &&
                             query_count <= SIZE_MAX / gpu_hit_size;
    char reason[128] = {0};
    sulfur_math_strategy strat = sulfur_math_choose_strategy(
        context, strat_key, work_ops, transfer, allow_multi, allow_sched,
        reason, sizeof(reason));
    const char *exclusion = "";

    if (strat == SULFUR_MATH_STRATEGY_SCHEDULED && allow_sched) {
        const double prep_started = sulfur_math_now();
        void *gpu_queries = malloc((size_t)(query_count * gpu_point_size));
        void *gpu_points = malloc((size_t)((uint64_t)point_count * gpu_point_size));
        void *gpu_hits = malloc((size_t)(query_count * gpu_hit_size));
        if (gpu_queries == NULL || gpu_points == NULL || gpu_hits == NULL) {
            free(gpu_queries); free(gpu_points); free(gpu_hits);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        if (wide) {
            const sulfur_vec3d *p = points;
            const sulfur_vec3d *q = queries;
            nearest_gpu_f64 *packed_points = gpu_points;
            nearest_gpu_f64 *packed_queries = gpu_queries;
            for (uint32_t i = 0U; i < point_count; ++i) {
                packed_points[i] = (nearest_gpu_f64){{p[i].x, p[i].y, p[i].z, 0.0}};
            }
            for (uint64_t i = 0U; i < query_count; ++i) {
                packed_queries[i] = (nearest_gpu_f64){{q[i].x, q[i].y, q[i].z, 0.0}};
            }
        } else {
            const sulfur_vec3f *p = points;
            const sulfur_vec3f *q = queries;
            nearest_gpu_f32 *packed_points = gpu_points;
            nearest_gpu_f32 *packed_queries = gpu_queries;
            for (uint32_t i = 0U; i < point_count; ++i) {
                packed_points[i] = (nearest_gpu_f32){{p[i].x, p[i].y, p[i].z, 0.0f}};
            }
            for (uint64_t i = 0U; i < query_count; ++i) {
                packed_queries[i] = (nearest_gpu_f32){{q[i].x, q[i].y, q[i].z, 0.0f}};
            }
        }
        const double pack_s = sulfur_math_now() - prep_started;
        const sulfur_compute_binding_description descriptions[3] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
             .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
             .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
             .access = SULFUR_COMPUTE_WRITE},
        };
        const sulfur_compute_program_description program_desc = {
            .spirv = wide ? (const void *)sulfur_math_nearest_fp64_spirv :
                            (const void *)sulfur_math_nearest_fp32_spirv,
            .spirv_size = wide ? sizeof(sulfur_math_nearest_fp64_spirv) :
                                 sizeof(sulfur_math_nearest_fp32_spirv),
            .entry_point = "main",
            .bindings = descriptions,
            .binding_count = 3U,
            .push_constant_size = 2U * sizeof(uint32_t),
            .local_size = {256U, 1U, 1U},
            .required_features = {.float_64 = wide},
        };
        sulfur_compute_program *program = NULL;
        const sulfur_math_program_id id = wide ? SULFUR_MATH_PROG_NEAREST_F64 :
                                               SULFUR_MATH_PROG_NEAREST_F32;
        sulfur_status status = sulfur_math_get_program(context, id, &program_desc, &program);
        if (status == SULFUR_STATUS_SUCCESS) {
            const sulfur_scheduler_binding bindings[3] = {
                {.binding = 0U, .input = gpu_queries,
                 .bytes_per_element = gpu_point_size},
                {.binding = 1U, .input = gpu_points,
                 .shared_bytes = (uint64_t)point_count * gpu_point_size},
                {.binding = 2U, .output = gpu_hits,
                 .bytes_per_element = gpu_hit_size},
            };
            nearest_state state = {.point_count = point_count};
            const sulfur_scheduler_workload workload = {
                .program = program,
                .element_count = query_count,
                .bindings = bindings,
                .binding_count = 3U,
                .partition = nearest_partition,
                .user = &state,
                .profile_key = ((uint64_t)wide << 48U) ^ point_count ^ 0x4E454152ULL,
            };
            sulfur_math_begin_operation(context);
            status = sulfur_math_execute_scheduled(context, SULFUR_MATH_CLASS_GEOMETRY,
                                                   wide, work_ops, transfer, &workload);
            if (status == SULFUR_STATUS_SUCCESS) {
                const double unpack_started = sulfur_math_now();
                if (wide) {
                    sulfur_nearest_hitd *destination = hits;
                    const nearest_gpu_hit_f64 *source = gpu_hits;
                    for (uint64_t i = 0U; i < query_count; ++i) {
                        destination[i] = (sulfur_nearest_hitd){source[i].distance,
                                                               source[i].point_index};
                    }
                } else {
                    sulfur_nearest_hitf *destination = hits;
                    const sulfur_nearest_hitf *source = gpu_hits;
                    for (uint64_t i = 0U; i < query_count; ++i) {
                        destination[i] = source[i];
                    }
                }
                const double unpack_s = sulfur_math_now() - unpack_started;
                sulfur_math_end_operation(context, operation_started);
                context->last_diagnostics.preparation_seconds = pack_s + unpack_s;
                snprintf(context->last_diagnostics.selection_reason,
                         sizeof(context->last_diagnostics.selection_reason), "%s", reason);
                const double rec = pack_s + unpack_s +
                                   context->last_diagnostics.upload_seconds +
                                   context->last_diagnostics.compute_host_seconds +
                                   context->last_diagnostics.readback_seconds;
                const bool cold = context->last_diagnostics.initialization_seconds > 0.0005 ||
                                  context->last_diagnostics.buffer_allocations > 0U ||
                                  context->last_diagnostics.participating_devices > 1U;
                sulfur_math_observe_strategy(
                    context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED,
                    rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds, cold);
            }
        }
        free(gpu_queries); free(gpu_points); free(gpu_hits);
        if (status == SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (status != SULFUR_STATUS_UNSUPPORTED) {
            return status;
        }
        sulfur_math_mark_strategy_unavailable(context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED);
        exclusion = "scheduled-nearest-unsupported";
        strat = allow_multi ? SULFUR_MATH_STRATEGY_NATIVE_MULTI
                            : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    }

    const double native_started = sulfur_math_now();
    nearest_mt_args args = {
        .wide = wide,
        .points = points,
        .point_count = point_count,
        .queries = queries,
        .hits = hits,
    };
    uint32_t workers_used = 0U;
    if (strat == SULFUR_MATH_STRATEGY_NATIVE_MULTI && allow_multi) {
        sulfur_native_pool *pool = sulfur_math_get_native_pool(context);
        if (pool != NULL && sulfur_native_pool_size(pool) > 1U) {
            workers_used = sulfur_scheduler_native_for(
                pool, query_count, work_ops, nearest_mt_fn, &args);
        }
    }
    if (workers_used == 0U) {
        workers_used = 1U;
        nearest_native_range(&args, 0U, query_count);
    }
    const double native_elapsed = sulfur_math_now() - native_started;
    const sulfur_math_strategy actual_strat = workers_used > 1U
        ? SULFUR_MATH_STRATEGY_NATIVE_MULTI : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    sulfur_math_observe_strategy(context, strat_key, actual_strat, native_elapsed, false);
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_GEOMETRY, wide, work_ops,
                                 transfer, native_elapsed, workers_used,
                                 workers_used > 1U ? "native-multi-nearest"
                                                   : "native-single-nearest",
                                 reason, exclusion);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_nearest_neighbors_f32(sulfur_math_context *context,
                                           const sulfur_vec3f *points, uint32_t point_count,
                                           const sulfur_vec3f *queries, uint64_t query_count,
                                           sulfur_nearest_hitf *hits)
{
    return nearest_batch(context, false, points, point_count, queries, query_count, hits);
}

sulfur_status sulfur_nearest_neighbors_f64(sulfur_math_context *context,
                                           const sulfur_vec3d *points, uint32_t point_count,
                                           const sulfur_vec3d *queries, uint64_t query_count,
                                           sulfur_nearest_hitd *hits)
{
    return nearest_batch(context, true, points, point_count, queries, query_count, hits);
}
