#include "benchmarks/benchmark.h"
#include "benchmarks/thread_pool.h"

#include <sulfur/scene.h>

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>

enum workload { SINGLE, CARTESIAN, SPHERICAL, GEODETIC, MIXED, CUSTOM, FRAMES, STATIC_SCENE, DYNAMIC_SCENE, MOVING, FULL_SCENE };

struct coordinate_bench {
    enum workload kind;
    uint32_t count;
    uint32_t threads;
    uint32_t expected_affected;
    sulfur_scene_node *nodes;
    sulfur_scene_asset asset;
    sulfur_scene_instance *instance;
    sulfur_reference_frame *frames;
    sulfur_coordinate_system chart[4];
    sulfur_coordinate_custom custom;
    double *input, *output;
    sulfur_mat4f *baseline;
};

struct backend_state {
    bench_thread_pool *pool;
    sulfur_math_context *math;
    struct coordinate_bench *work;
    sulfur_vec3d *cartesian_input, *cartesian_output;
    atomic_int status;
    uint32_t iteration, affected;
};

static sulfur_status curve(const double *p, double *out, void *user)
{
    (void)user;
    out[0] = p[0]; out[1] = p[1] + .25 * p[0] * p[0]; out[2] = p[2];
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status frame_move(double t, sulfur_mat4d *matrix, void *user)
{
    (void)user;
    *matrix = sulfur_transform_translation_f64((sulfur_vec3d){0, t, 0});
    return SULFUR_STATUS_SUCCESS;
}

static void release(void *raw)
{
    struct coordinate_bench *work = raw;
    sulfur_scene_instance_destroy(work->instance);
    free(work->baseline);
    free(work->frames);
    free(work->nodes);
    free(work->output);
    free(work->input);
    free(work);
}

static unsigned chart_of(const struct coordinate_bench *work, uint64_t index)
{
    switch (work->kind) {
        case SINGLE:
        case SPHERICAL: return 1U;
        case GEODETIC: return 2U;
        case CUSTOM: return 3U;
        case MIXED: return (unsigned)((index * 4U) / work->count);
        default: return 0U;
    }
}

static bool prepare(const bench_config *config, enum workload kind, void **out, bench_workload_info *info,
    char *error, size_t error_size)
{
    static const uint32_t points[] = {256U, 4096U, 65536U, 1048576U};
    static const uint32_t nodes[] = {256U, 4096U, 32768U, 262144U};
    static const uint32_t depth[] = {16U, 64U, 256U, 1024U};
    struct coordinate_bench *work = calloc(1U, sizeof(*work));
    if (work == NULL) {
        snprintf(error, error_size, "workload allocation failed");
        return false;
    }
    work->kind = kind;
    work->threads = config->threads;
    work->count = kind == SINGLE ? 1U : kind == FRAMES ? depth[config->size] :
        kind < FRAMES ? points[config->size] : nodes[config->size];
    const uint32_t count = work->count;
    *info = (bench_workload_info){.primary_work = count};
    snprintf(info->precision_label, sizeof(info->precision_label), "%s",
        kind < STATIC_SCENE || kind == MOVING ? "fp64" : "fp32 Cartesian");
    snprintf(info->primary_unit, sizeof(info->primary_unit), "%s", kind < FRAMES ? "positions/s" : "nodes/s");
    if (kind < FRAMES) {
        work->custom = (sulfur_coordinate_custom){.dimensions = 3, .embedding_dimensions = 3, .forward = curve, .thread_safe = true};
        work->chart[1].kind = SULFUR_COORDINATE_SPHERICAL;
        work->chart[2] = (sulfur_coordinate_system){SULFUR_COORDINATE_GEODETIC, 3396200, 3376200, NULL};
        work->chart[3] = (sulfur_coordinate_system){.kind = SULFUR_COORDINATE_CUSTOM, .custom = &work->custom};
        work->input = calloc((size_t)count * 3U, sizeof(*work->input));
        work->output = calloc((size_t)count * 3U, sizeof(*work->output));
        if (work->input == NULL || work->output == NULL) {
            goto fail;
        }
        for (uint32_t i = 0U; i < count; ++i) {
            const double t = 1.0 + (i % 97U) * .125;
            double *p = work->input + 3U * i;
            switch (chart_of(work, i)) {
                case 1U: p[0] = t; p[1] = SULFUR_MATH_PI_F64 / 2; p[2] = SULFUR_MATH_PI_F64 / 2; break;
                case 2U: p[0] = SULFUR_MATH_PI_F64 / 4; p[1] = 0; p[2] = t; break;
                default: p[0] = t; p[1] = 2; p[2] = 3; break;
            }
        }
        info->input_host_bytes = info->output_host_bytes = (size_t)count * 3U * sizeof(double);
    } else if (kind == FRAMES) {
        work->frames = calloc(count, sizeof(*work->frames));
        if (work->frames == NULL) {
            goto fail;
        }
        for (uint32_t i = 0U; i < count; ++i) {
            work->frames[i] = (sulfur_reference_frame){.parent = i > 0U ? &work->frames[i-1] : NULL,
                .origin = {1, 0, 0}, .orientation = {0,0,0,1}, .units = 1};
        }
        work->output = calloc(1U, sizeof(sulfur_mat4d));
        if (work->output == NULL) {
            goto fail;
        }
        info->input_host_bytes = count * sizeof(*work->frames);
        info->output_host_bytes = sizeof(sulfur_mat4d);
    } else {
        work->nodes = calloc(count, sizeof(*work->nodes));
        if (work->nodes == NULL) {
            goto fail;
        }
        if (kind == MOVING) {
            work->frames = calloc(count / 64U, sizeof(*work->frames));
            if (work->frames == NULL) {
                goto fail;
            }
            for (uint32_t i = 0U; i < count / 64U; ++i) {
                work->frames[i] = (sulfur_reference_frame){.origin = {1e12, 0, 0}, .orientation = {0,0,0,1},
                    .units = 1, .motion = frame_move};
            }
        }
        for (uint32_t i = 0U; i < count; ++i) {
            work->nodes[i] = sulfur_scene_node_default();
            work->nodes[i].parent = i % 16U == 0U ? UINT32_MAX : i - 1U;
            work->nodes[i].local = sulfur_transform_translation_f32((sulfur_vec3f){1, 0, 0});
            if (kind == MOVING && i % 64U == 0U) {
                work->nodes[i].placement.frame = &work->frames[i / 64U];
            }
        }
        work->asset = (sulfur_scene_asset){.nodes = work->nodes, .node_count = count};
        if (sulfur_scene_instance_create(&work->asset, &work->instance) != SULFUR_STATUS_SUCCESS) {
            goto fail;
        }
        if (kind != MOVING) {
            work->baseline = calloc(count, sizeof(*work->baseline));
            if (work->baseline == NULL) {
                goto fail;
            }
        }
        work->expected_affected = kind == MOVING ? count / 4U : kind == DYNAMIC_SCENE ? 16U : kind == FULL_SCENE ? count : 0U;
        info->input_host_bytes = count * sizeof(*work->nodes);
        info->output_host_bytes = count * (kind == MOVING ? sizeof(sulfur_mat4d) : sizeof(sulfur_mat4f));
    }
    snprintf(info->description, sizeof(info->description), "%u %s, %u affected per update", count,
        kind < FRAMES ? "positions" : kind == FRAMES ? "frame levels" : "nodes", work->expected_affected);
    *out = work;
    return true;
fail:
    release(work);
    snprintf(error, error_size, "workload initialization failed");
    return false;
}

static bool initialize(void *raw, bench_backend_id backend, void **out, bench_init_info *info, char *skip, size_t size)
{
    struct coordinate_bench *work = raw;
    const bool coordinate = work->kind < FRAMES;
    const bool baseline = backend == BENCH_BACKEND_NATIVE_SINGLE && work->baseline != NULL;
    if ((backend != BENCH_BACKEND_NATIVE_SINGLE && backend != BENCH_BACKEND_SULFUR_MATH &&
         !(backend == BENCH_BACKEND_NATIVE_MULTI && coordinate)) ||
        (work->kind == MOVING && backend != BENCH_BACKEND_SULFUR_MATH)) {
        snprintf(skip, size, "no backend for this workload");
        return false;
    }
    struct backend_state *state = calloc(1U, sizeof(*state));
    if (state == NULL) {
        snprintf(skip, size, "backend allocation failed");
        return false;
    }
    state->work = work;
    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        state->pool = bench_pool_create(work->threads);
        if (state->pool == NULL) {
            snprintf(skip, size, "reference worker pool unavailable");
            free(state);
            return false;
        }
    }
    if (backend == BENCH_BACKEND_SULFUR_MATH && coordinate &&
        sulfur_math_context_create(&state->math) != SULFUR_STATUS_SUCCESS) {
        snprintf(skip, size, "Math context unavailable");
        free(state);
        return false;
    }
    if (state->math != NULL && work->kind == CARTESIAN) {
        state->cartesian_input = malloc(work->count * sizeof(*state->cartesian_input));
        state->cartesian_output = malloc(work->count * sizeof(*state->cartesian_output));
        if (state->cartesian_input == NULL || state->cartesian_output == NULL) {
            free(state->cartesian_input);
            free(state->cartesian_output);
            sulfur_math_context_destroy(state->math);
            free(state);
            snprintf(skip, size, "Cartesian comparison allocation failed");
            return false;
        }
        for (uint32_t i = 0U; i < work->count; ++i) {
            const double *p = work->input + 3U * i;
            state->cartesian_input[i] = (sulfur_vec3d){p[0], p[1], p[2]};
        }
    }
    atomic_init(&state->status, SULFUR_STATUS_SUCCESS);
    *out = state;
    *info = (bench_init_info){.host_bytes = sizeof(*state) + work->count * (coordinate ? 6U * sizeof(double) : 0U)};
    snprintf(info->device_label, sizeof(info->device_label), "%s", baseline ? "CPU parent-first baseline" : "CPU");
    return true;
}

static void convert_range(void *context, uint64_t begin, uint64_t end, uint32_t worker)
{
    (void)worker;
    struct backend_state *state = context;
    struct coordinate_bench *work = state->work;
    while (begin < end) {
        const unsigned index = chart_of(work, begin);
        const uint64_t stop = work->kind == MIXED ? (uint64_t)(index + 1U) * work->count / 4U : end;
        const uint64_t next = stop < end ? stop : end;
        sulfur_status status;
        if (state->math != NULL && work->kind == CARTESIAN) {
            status = sulfur_transform_points_f64(state->math, sulfur_mat4d_identity(),
                state->cartesian_input + begin, state->cartesian_output + begin, next - begin);
        } else {
            status = state->math == NULL
                ? sulfur_coordinate_convert_bulk_f64(&work->chart[index], NULL, work->input + begin * 3U,
                                                     work->output + begin * 3U, next - begin)
                : sulfur_coordinate_convert_scheduled_f64(state->math, &work->chart[index], NULL,
                    work->input + begin * 3U, work->output + begin * 3U, next - begin);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            atomic_store(&state->status, status);
            return;
        }
        begin = next;
    }
}

static bool run(void *raw, bench_backend_id backend, void *context, bench_run_timing *timing,
    char *error, size_t size)
{
    struct coordinate_bench *work = raw;
    struct backend_state *state = context;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const uint32_t last = work->count - 1U;
    ++state->iteration;
    const double started = bench_now_seconds();
    if (work->kind < FRAMES) {
        atomic_store(&state->status, SULFUR_STATUS_SUCCESS);
        if (state->pool != NULL) {
            bench_pool_parallel_for(state->pool, work->count, convert_range, state);
        } else {
            convert_range(state, 0U, work->count, 0U);
        }
        status = atomic_load(&state->status);
    } else if (work->kind == FRAMES) {
        sulfur_mat4d result;
        status = sulfur_reference_frame_resolve(&work->frames[last], 0.0, &result);
        if (status == SULFUR_STATUS_SUCCESS) {
            work->output[0] = result.m[3];
        }
    } else {
        const uint32_t affected = work->count / 2U;
        const sulfur_mat4f local = sulfur_transform_translation_f32((sulfur_vec3f){(float)(1U - state->iteration % 2U), 0, 0});
        if (backend == BENCH_BACKEND_NATIVE_SINGLE && work->baseline != NULL) {
            const sulfur_mat4f root = work->kind == FULL_SCENE
                ? sulfur_transform_translation_f32((sulfur_vec3f){(float)state->iteration, 0, 0}) : sulfur_mat4f_identity();
            for (uint32_t i = 0U; i < work->count; ++i) {
                const uint32_t parent = work->nodes[i].parent;
                const sulfur_mat4f model = work->kind == DYNAMIC_SCENE && i == affected ? local : work->nodes[i].local;
                work->baseline[i] = sulfur_mat4f_multiply(parent == UINT32_MAX ? root : work->baseline[parent], model);
                if (!sulfur_transform_is_affine_f32(work->baseline[i])) {
                    status = SULFUR_STATUS_INVALID_RANGE;
                    break;
                }
            }
            state->affected = work->count;
        } else {
            if (work->kind == DYNAMIC_SCENE) {
                status = sulfur_scene_instance_set_local(work->instance, affected, local);
            }
            if (work->kind == FULL_SCENE) {
                status = sulfur_scene_instance_set_root(work->instance,
                    sulfur_transform_translation_f32((sulfur_vec3f){(float)state->iteration, 0, 0}));
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_scene_instance_update_at(work->instance, state->iteration);
                state->affected = sulfur_scene_instance_updated_nodes(work->instance);
            }
        }
    }
    const double elapsed = bench_now_seconds() - started;
    *timing = (bench_run_timing){.total_s = elapsed, .compute_host_s = elapsed};
    if (state->math != NULL) {
        bench_apply_sulfur_diag(state->math, timing);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        snprintf(error, size, "coordinate or Scene operation failed (%d)", status);
    }
    return status == SULFUR_STATUS_SUCCESS;
}

static void verify(void *raw, bench_backend_id backend, void *context, bench_verify_info *out)
{
    const struct backend_state *state = context;
    const struct coordinate_bench *work = raw;
    double error = 0.0;
    bool valid = true;
    if (work->kind < FRAMES) {
        for (uint32_t i = 0U; i < work->count; ++i) {
            const double t = work->input[i * 3U];
            const double *p = work->output + i * 3U;
            const sulfur_vec3d observed = state->cartesian_output != NULL ? state->cartesian_output[i] :
                (sulfur_vec3d){p[0], p[1], p[2]};
            sulfur_vec3d goal = {t, 2, 3};
            switch (chart_of(work, i)) {
                case 1U: goal = (sulfur_vec3d){0, t, 0}; break;
                case 2U: {
                    const double a = 3396200, b = 3376200, h = work->input[i * 3U + 2U];
                    const double normal = 1.0 / sqrt(a * a + b * b);
                    goal = (sulfur_vec3d){a * a * normal + h / sqrt(2), 0, b * b * normal + h / sqrt(2)};
                    break;
                }
                case 3U: goal.y = 2 + .25 * t * t; break;
                default: break;
            }
            valid &= isfinite(observed.x) && isfinite(observed.y) && isfinite(observed.z);
            error = fmax(error, sulfur_vec3d_length(sulfur_vec3d_sub(observed, goal)));
        }
    } else if (work->kind == FRAMES) {
        error = fabs(work->output[0] - work->count);
    } else {
        const uint32_t index = work->count / 2U + 15U;
        const double x = work->kind == DYNAMIC_SCENE ? 16U - state->iteration % 2U :
            work->kind == FULL_SCENE ? 16U + state->iteration : 16U;
        if (backend == BENCH_BACKEND_NATIVE_SINGLE && work->baseline != NULL) {
            error = fabs(work->baseline[index].m[3] - x);
        } else {
            sulfur_mat4d matrix;
            valid = sulfur_scene_instance_get_world_f64(work->instance, index, &matrix, NULL) == SULFUR_STATUS_SUCCESS;
            error = fabs(matrix.m[3] - x - (work->kind == MOVING ? 1e12 : 0.0));
            if (work->kind == MOVING) {
                error = fmax(error, fabs(matrix.m[7] - state->iteration));
            }
            valid &= state->affected == work->expected_affected;
        }
    }
    *out = (bench_verify_info){.passed = valid && error < 1e-7, .max_abs_err = error};
    snprintf(out->summary, sizeof(out->summary), "max absolute error %.3g, %u nodes evaluated", error, state->affected);
}

static void cleanup(void *raw, bench_backend_id backend, void *context)
{
    (void)raw; (void)backend;
    struct backend_state *state = context;
    free(state->cartesian_output);
    free(state->cartesian_input);
    bench_pool_destroy(state->pool);
    sulfur_math_context_destroy(state->math);
    free(state);
}

#define COORD_BENCH(symbol, key, title_text, kind) \
    static bool prepare_##symbol(const bench_config *config, void **out, bench_workload_info *info, char *error, size_t size) \
    { return prepare(config, kind, out, info, error, size); } \
    const bench_descriptor *bench_coordinate_##symbol##_descriptor(void) \
    { \
        static const bench_descriptor descriptor = {.name = key, .title = title_text, .discipline = "Computational Geometry", \
            .size_summary = "four sizes up to 1,048,576 points or 262,144 nodes", .prepare = prepare_##symbol, \
            .init_backend = initialize, .run_once = run, .verify = verify, .cleanup_backend = cleanup, .destroy = release}; \
        return &descriptor; \
    }

COORD_BENCH(single, "coordinate-single", "Single spherical conversion", SINGLE)
COORD_BENCH(cartesian, "coordinate-cartesian", "Bulk Cartesian conversion", CARTESIAN)
COORD_BENCH(spherical, "coordinate-spherical", "Bulk spherical conversion", SPHERICAL)
COORD_BENCH(geodetic, "coordinate-geodetic", "Bulk geodetic conversion", GEODETIC)
COORD_BENCH(mixed, "coordinate-mixed", "Mixed coordinate conversion", MIXED)
COORD_BENCH(custom, "coordinate-custom", "Custom coordinate conversion", CUSTOM)
COORD_BENCH(frames, "coordinate-frames", "Deep reference frames", FRAMES)
COORD_BENCH(static_scene, "scene-static", "Unchanged Cartesian scene", STATIC_SCENE)
COORD_BENCH(dynamic_scene, "scene-dynamic", "Incremental Cartesian scene", DYNAMIC_SCENE)
COORD_BENCH(moving, "scene-moving", "Time-dependent reference frames", MOVING)
COORD_BENCH(full_scene, "scene-full", "Fully invalidated Cartesian scene", FULL_SCENE)
