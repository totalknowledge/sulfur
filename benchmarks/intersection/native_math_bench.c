#include "benchmarks/benchmark.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

enum operation { VECTOR, FIXED_MATRIX, INVERSE, QUATERNION, NORMALS };

struct native_case {
    enum operation operation;
    size_t count;
    bool wide;
    double *results;
    sulfur_vec3f *positions;
    sulfur_surface_normals normals;
};

static bool prepare(const bench_config *config, enum operation operation, void **raw,
    bench_workload_info *info, char *error, size_t size)
{
    static const size_t counts[] = {16384U, 65536U, 262144U, 1048576U};
    struct native_case *work = calloc(1U, sizeof(*work));
    if (work == NULL) {
        snprintf(error, size, "benchmark allocation failed");
        return false;
    }
    work->operation = operation;
    work->wide = config->precision == BENCH_PREC_FP64;
    work->count = counts[config->size];
    *info = (bench_workload_info){.primary_work = work->count, .primary_unit = "operations/s"};
    if (operation == NORMALS) {
        work->count /= 4U;
        info->primary_work = work->count;
        work->positions = malloc(3U * work->count * sizeof(*work->positions));
        if (work->positions != NULL) {
            for (size_t i = 0U; i < work->count; ++i) {
                const float x = (float)(i * 2U);
                work->positions[3U*i] = (sulfur_vec3f){x, 0, 0};
                work->positions[3U*i + 1U] = (sulfur_vec3f){x + 1, 0, 0};
                work->positions[3U*i + 2U] = (sulfur_vec3f){x, 1, 0};
            }
        }
        info->input_host_bytes = 3U * work->count * sizeof(*work->positions);
        info->output_host_bytes = 3U * work->count * (sizeof(sulfur_vec3f) + 2U * sizeof(uint32_t));
    } else {
        work->results = malloc(work->count * sizeof(*work->results));
        info->output_host_bytes = work->count * sizeof(*work->results);
    }
    if (work->positions == NULL && work->results == NULL) {
        free(work);
        snprintf(error, size, "benchmark storage allocation failed");
        return false;
    }
    snprintf(info->description, sizeof(info->description), "%zu operations", work->count);
    snprintf(info->precision_label, sizeof(info->precision_label), "%s",
        work->wide && operation != NORMALS ? "fp64" : "fp32");
    *raw = work;
    return true;
}

static bool initialize(void *raw, bench_backend_id backend, void **context, bench_init_info *info,
    char *skip, size_t size)
{
    if (backend != BENCH_BACKEND_NATIVE_SINGLE) {
        snprintf(skip, size, "context-independent native Math operation");
        return false;
    }
    const struct native_case *work = raw;
    *context = raw;
    *info = (bench_init_info){.device_label = "CPU", .host_bytes = sizeof(*work) +
        work->count * (work->operation == NORMALS ? 3U * sizeof(sulfur_vec3f) : sizeof(double))};
    return true;
}

static bool run(void *raw, bench_backend_id backend, void *context, bench_run_timing *timing, char *error, size_t size)
{
    (void)backend;
    (void)context;
    struct native_case *work = raw;
    const sulfur_mat4d affine = {{1, 0, 0, 0, 0, 2, 0, 0, 0, 0, 4, 0, 0, 0, 0, 1}};
    const sulfur_mat4f affine32 = {{1, 0, 0, 0, 0, 2, 0, 0, 0, 0, 4, 0, 0, 0, 0, 1}};
    const sulfur_quatd q = {0, 0, 1, 0};
    const sulfur_quatf q32 = {0, 0, 1, 0};
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    sulfur_surface_normals_destroy(&work->normals);
    const double begin = bench_now_seconds();
    if (work->operation == NORMALS) {
        const sulfur_surface_normal_description surface = {.positions = work->positions, .vertex_count = (uint32_t)(3U*work->count),
            .smooth = true, .crease_radians = SULFUR_MATH_PI_F64};
        status = sulfur_surface_normals_generate(&surface, &work->normals);
    } else {
        for (size_t i = 0U; i < work->count && status == SULFUR_STATUS_SUCCESS; ++i) {
            const double x = 1.0 + (double)(i % 64U) * .125;
            switch (work->operation) {
                case VECTOR:
                    work->results[i] = work->wide ? sulfur_vec3d_cross((sulfur_vec3d){x,0,0}, (sulfur_vec3d){0,2,0}).z :
                        sulfur_vec3f_cross((sulfur_vec3f){(float)x,0,0}, (sulfur_vec3f){0,2,0}).z;
                    break;
                case FIXED_MATRIX:
                    work->results[i] = work->wide ? sulfur_mat4d_multiply(affine,
                        sulfur_transform_translation_f64((sulfur_vec3d){0,x,0})).m[7] : sulfur_mat4f_multiply(affine32,
                        sulfur_transform_translation_f32((sulfur_vec3f){0,(float)x,0})).m[7];
                    break;
                case INVERSE:
                    if (work->wide) {
                        sulfur_mat4d m = affine, inverse;
                        m.m[7] = x;
                        status = sulfur_mat4d_inverse(m, &inverse);
                        if (status == SULFUR_STATUS_SUCCESS) {
                            work->results[i] = inverse.m[7];
                        }
                    } else {
                        sulfur_mat4f m = affine32, inverse;
                        m.m[7] = (float)x;
                        status = sulfur_mat4f_inverse(m, &inverse);
                        if (status == SULFUR_STATUS_SUCCESS) {
                            work->results[i] = inverse.m[7];
                        }
                    }
                    break;
                case QUATERNION:
                    if (work->wide) {
                        sulfur_vec3d result;
                        status = sulfur_quatd_rotate_vec3(q, (sulfur_vec3d){x,0,0}, &result);
                        if (status == SULFUR_STATUS_SUCCESS) {
                            work->results[i] = result.x;
                        }
                    } else {
                        sulfur_vec3f result;
                        status = sulfur_quatf_rotate_vec3(q32, (sulfur_vec3f){(float)x,0,0}, &result);
                        if (status == SULFUR_STATUS_SUCCESS) {
                            work->results[i] = result.x;
                        }
                    }
                    break;
                case NORMALS: break;
            }
        }
    }
    const double elapsed = bench_now_seconds() - begin;
    *timing = (bench_run_timing){.total_s = elapsed, .compute_host_s = elapsed};
    if (status != SULFUR_STATUS_SUCCESS) {
        snprintf(error, size, "native operation failed (%d)", status);
    }
    return status == SULFUR_STATUS_SUCCESS;
}

static void verify(void *raw, bench_backend_id backend, void *context, bench_verify_info *out)
{
    (void)backend;
    (void)context;
    const struct native_case *work = raw;
    bool valid = true;
    double error = 0.0;
    if (work->operation == NORMALS) {
        valid = work->normals.vertex_count == 3U * work->count && work->normals.index_count == 3U * work->count;
        for (uint32_t i = 0U; valid && i < work->normals.vertex_count; ++i) {
            const sulfur_vec3f n = work->normals.normals[i];
            valid = n.x == 0.f && n.y == 0.f && n.z == 1.f && work->normals.indices[i] < work->normals.vertex_count;
        }
    } else {
        for (size_t i = 0U; i < work->count; ++i) {
            const double x = 1.0 + (double)(i % 64U) * .125;
            const double expected = work->operation == INVERSE ? -.5 * x : work->operation == QUATERNION ? -x : 2 * x;
            valid &= isfinite(work->results[i]);
            error = fmax(error, fabs(work->results[i] - expected));
        }
    }
    *out = (bench_verify_info){.passed = valid && error < 1e-6, .max_abs_err = error};
    snprintf(out->summary, sizeof(out->summary), "analytical check, max error %.3g", error);
}

static void cleanup(void *raw, bench_backend_id backend, void *context)
{
    (void)raw;
    (void)backend;
    (void)context;
}

static void destroy(void *raw)
{
    struct native_case *work = raw;
    sulfur_surface_normals_destroy(&work->normals);
    free(work->positions);
    free(work->results);
    free(work);
}

#define NATIVE_BENCH(symbol, key, title_text, operation) \
    static bool prepare_##symbol(const bench_config *config, void **out, bench_workload_info *info, char *error, size_t size) \
    { return prepare(config, operation, out, info, error, size); } \
    const bench_descriptor *bench_native_##symbol##_descriptor(void) \
    { \
        static const bench_descriptor descriptor = {.name = key, .title = title_text, .discipline = "Computational Geometry", \
            .size_summary = "four presets from 16,384 to 1,048,576 operations (one quarter as many triangles)", \
            .prepare = prepare_##symbol, .init_backend = initialize, .run_once = run, .verify = verify, \
            .cleanup_backend = cleanup, .destroy = destroy}; \
        return &descriptor; \
    }

NATIVE_BENCH(vector, "native-vector", "Native vector cross product", VECTOR)
NATIVE_BENCH(fixed_matrix, "native-fixed-matrix", "Fixed-size affine matrix multiplication", FIXED_MATRIX)
NATIVE_BENCH(inverse, "native-inverse", "Fixed-size affine matrix inverse", INVERSE)
NATIVE_BENCH(quaternion, "native-quaternion", "Quaternion vector rotation", QUATERNION)
NATIVE_BENCH(normals, "native-normals", "Native surface normals", NORMALS)
