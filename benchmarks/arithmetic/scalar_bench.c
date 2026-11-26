#include "benchmarks/benchmark.h"
#include "benchmarks/thread_pool.h"

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct scalar_ctx {
    bench_config cfg;
    sulfur_math_type type;
    uint32_t operation;
    uint64_t count;
    uint64_t bytes;
    void *input;
} scalar_ctx;

typedef struct scalar_backend {
    void *output;
    bench_thread_pool *pool;
} scalar_backend;

typedef struct scalar_slice {
    const scalar_ctx *ctx;
    scalar_backend *backend;
    bool sulfur;
    atomic_bool failed;
} scalar_slice;

static const char *const scalar_operations[] = {
    "abs", "min", "max", "clamp", "lerp", "approx", "deg-to-rad",
    "rad-to-deg", "wrap-angle",
};

static uint64_t scalar_element_size(sulfur_math_type type)
{
    return type == SULFUR_MATH_F64 || type == SULFUR_MATH_I64 ||
           type == SULFUR_MATH_U64 ? 8U : 4U;
}

static bool scalar_prepare(const bench_config *cfg, void **out, bench_workload_info *info,
                           char *error, size_t error_size)
{
    static const uint64_t sizes[4] = {
        1000000ULL, 16000000ULL, 128000000ULL, 512000000ULL,
    };
    sulfur_math_type type = cfg->data_type_explicit ? cfg->data_type :
        (cfg->precision == BENCH_PREC_FP64 ? SULFUR_MATH_F64 : SULFUR_MATH_F32);
    const char *name = cfg->operation == NULL ? "abs" : cfg->operation;
    uint32_t operation = 9U;
    for (uint32_t i = 0U; i < 9U; ++i) {
        if (strcmp(name, scalar_operations[i]) == 0) operation = i;
    }
    bool floating = type == SULFUR_MATH_F32 || type == SULFUR_MATH_F64;
    bool signed_int = type == SULFUR_MATH_I32 || type == SULFUR_MATH_I64;
    if (operation == 9U || (!floating && operation >= 4U) ||
        (operation == 0U && !floating && !signed_int)) {
        snprintf(error, error_size, "operation %s is not applicable to selected type", name);
        return false;
    }
    uint64_t count = cfg->sort_elements == 0U ? sizes[cfg->size] : cfg->sort_elements;
    uint64_t bytes = 0U;
    if (count == 0U || !bench_mul_u64(count, scalar_element_size(type), &bytes) ||
        bytes > SIZE_MAX) {
        snprintf(error, error_size, "scalar dataset size overflow");
        return false;
    }
    scalar_ctx *ctx = calloc(1U, sizeof(*ctx));
    if (ctx == NULL) {
        snprintf(error, error_size, "allocation failed");
        return false;
    }
    ctx->cfg = *cfg;
    ctx->type = type;
    ctx->operation = operation;
    ctx->count = count;
    ctx->bytes = bytes;
    ctx->input = malloc((size_t)bytes);
    if (ctx->input == NULL) {
        free(ctx);
        snprintf(error, error_size, "input allocation failed");
        return false;
    }
    for (uint64_t i = 0U; i < count; ++i) {
        int64_t v = (int64_t)(i % 2047U) - 1023;
        switch (type) {
            case SULFUR_MATH_F32: ((float *)ctx->input)[i] = (float)v / 17.0f; break;
            case SULFUR_MATH_F64: ((double *)ctx->input)[i] = (double)v / 17.0; break;
            case SULFUR_MATH_I32: ((int32_t *)ctx->input)[i] = (int32_t)v; break;
            case SULFUR_MATH_U32: ((uint32_t *)ctx->input)[i] = (uint32_t)(v + 1023); break;
            case SULFUR_MATH_I64: ((int64_t *)ctx->input)[i] = v; break;
            case SULFUR_MATH_U64: ((uint64_t *)ctx->input)[i] = (uint64_t)(v + 1023); break;
        }
    }
    snprintf(info->description, sizeof(info->description), "%llu values, %s, %s",
             (unsigned long long)count,
             type == SULFUR_MATH_F32 ? "FP32" : type == SULFUR_MATH_F64 ? "FP64" :
             type == SULFUR_MATH_I32 ? "I32" : type == SULFUR_MATH_U32 ? "U32" :
             type == SULFUR_MATH_I64 ? "I64" : "U64", name);
    snprintf(info->precision_label, sizeof(info->precision_label), "%s",
             type == SULFUR_MATH_F32 ? "FP32" : type == SULFUR_MATH_F64 ? "FP64" :
             type == SULFUR_MATH_I32 ? "I32" : type == SULFUR_MATH_U32 ? "U32" :
             type == SULFUR_MATH_I64 ? "I64" : "U64");
    info->primary_work = (double)count * 1.0e-6;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "MValues/s");
    info->input_host_bytes = bytes;
    info->output_host_bytes = bytes;
    *out = ctx;
    return true;
}

static void scalar_destroy(void *raw)
{
    scalar_ctx *ctx = raw;
    if (ctx == NULL) return;
    free(ctx->input);
    free(ctx);
}

static bool scalar_init(void *raw, bench_backend_id backend, void **out,
                        bench_init_info *info, char *skip, size_t skip_size)
{
    const scalar_ctx *ctx = raw;
    if (backend == BENCH_BACKEND_RAW_VULKAN || backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        snprintf(skip, skip_size, "scalar public APIs have no GPU or Compute execution path");
        return false;
    }
    scalar_backend *be = calloc(1U, sizeof(*be));
    if (be == NULL) {
        snprintf(skip, skip_size, "allocation failed");
        return false;
    }
    be->output = malloc((size_t)ctx->bytes);
    if (backend == BENCH_BACKEND_NATIVE_MULTI) be->pool = bench_pool_create(ctx->cfg.threads);
    if (be->output == NULL || (backend == BENCH_BACKEND_NATIVE_MULTI && be->pool == NULL)) {
        free(be->output);
        bench_pool_destroy(be->pool);
        free(be);
        snprintf(skip, skip_size, "backend allocation failed");
        return false;
    }
    info->host_bytes = ctx->bytes;
    *out = be;
    return true;
}

#define SCALAR_FLOAT_LOOP(TYPE, SUFFIX, FABS, FMIN, FMAX, FMOD, PI) \
    do { \
        const TYPE *in = ctx->input; \
        TYPE *out = args->backend->output; \
        for (uint64_t i = begin; i < end; ++i) { \
            TYPE x = in[i]; \
            TYPE y = (TYPE)0.5; \
            TYPE v = x; \
            if (args->sulfur) { \
                switch (ctx->operation) { \
                    case 0U: v = sulfur_math_abs_##SUFFIX(x); break; \
                    case 1U: v = sulfur_math_min_##SUFFIX(x, y); break; \
                    case 2U: v = sulfur_math_max_##SUFFIX(x, y); break; \
                    case 3U: v = sulfur_math_clamp_##SUFFIX(x, (TYPE)-1, (TYPE)1); break; \
                    case 4U: v = sulfur_math_lerp_##SUFFIX(x, y, (TYPE)0.25); break; \
                    case 5U: v = sulfur_math_approx_equal_##SUFFIX(x, x + (TYPE)0.00001, \
                                (TYPE)0.001, (TYPE)0.001) ? (TYPE)1 : (TYPE)0; break; \
                    case 6U: v = sulfur_math_deg_to_rad_##SUFFIX(x); break; \
                    case 7U: v = sulfur_math_rad_to_deg_##SUFFIX(x); break; \
                    case 8U: v = sulfur_math_wrap_angle_##SUFFIX(x); break; \
                } \
            } else { \
                switch (ctx->operation) { \
                    case 0U: v = FABS(x); break; \
                    case 1U: v = FMIN(x, y); break; \
                    case 2U: v = FMAX(x, y); break; \
                    case 3U: v = FMIN((TYPE)1, FMAX((TYPE)-1, x)); break; \
                    case 4U: v = x * (TYPE)0.75 + y * (TYPE)0.25; break; \
                    case 5U: v = FABS(x - (x + (TYPE)0.00001)) <= \
                                (TYPE)0.001 + (TYPE)0.001 * \
                                FMAX(FABS(x), FABS(x + (TYPE)0.00001)) ? (TYPE)1 : (TYPE)0; break; \
                    case 6U: v = x * ((TYPE)(PI) / (TYPE)180); break; \
                    case 7U: v = x * ((TYPE)180 / (TYPE)(PI)); break; \
                    case 8U: { \
                        TYPE two_pi = (TYPE)2 * (TYPE)(PI); \
                        v = FMOD(x + (TYPE)(PI), two_pi); \
                        if (v < (TYPE)0) v += two_pi; \
                        v -= (TYPE)(PI); \
                        break; \
                    } \
                } \
            } \
            out[i] = v; \
        } \
    } while (false)

#define SCALAR_INT_LOOP(TYPE, SUFFIX, ABS_CALL, ABS_NATIVE) \
    do { \
        const TYPE *in = ctx->input; \
        TYPE *out = args->backend->output; \
        for (uint64_t i = begin; i < end; ++i) { \
            TYPE x = in[i]; \
            TYPE y = (TYPE)500; \
            TYPE v = x; \
            if (args->sulfur) { \
                switch (ctx->operation) { \
                    case 0U: \
                        if ((ABS_CALL) != SULFUR_STATUS_SUCCESS) \
                            atomic_store(&args->failed, true); \
                        break; \
                    case 1U: v = sulfur_math_min_##SUFFIX(x, y); break; \
                    case 2U: v = sulfur_math_max_##SUFFIX(x, y); break; \
                    case 3U: v = sulfur_math_clamp_##SUFFIX(x, (TYPE)100, (TYPE)900); break; \
                } \
            } else { \
                switch (ctx->operation) { \
                    case 0U: v = (ABS_NATIVE); break; \
                    case 1U: v = x < y ? x : y; break; \
                    case 2U: v = x > y ? x : y; break; \
                    case 3U: v = x < (TYPE)100 ? (TYPE)100 : \
                                  x > (TYPE)900 ? (TYPE)900 : x; break; \
                } \
            } \
            out[i] = v; \
        } \
    } while (false)

static void scalar_slice_run(void *raw, uint64_t begin, uint64_t end, uint32_t worker)
{
    (void)worker;
    scalar_slice *args = raw;
    const scalar_ctx *ctx = args->ctx;
    switch (ctx->type) {
        case SULFUR_MATH_F32:
            SCALAR_FLOAT_LOOP(float, f32, fabsf, fminf, fmaxf, fmodf, SULFUR_MATH_PI_F32);
            break;
        case SULFUR_MATH_F64:
            SCALAR_FLOAT_LOOP(double, f64, fabs, fmin, fmax, fmod, SULFUR_MATH_PI_F64);
            break;
        case SULFUR_MATH_I32:
            SCALAR_INT_LOOP(int32_t, i32, sulfur_math_abs_i32(x, &v),
                            x < 0 ? -x : x); break;
        case SULFUR_MATH_U32:
            SCALAR_INT_LOOP(uint32_t, u32, SULFUR_STATUS_SUCCESS, x); break;
        case SULFUR_MATH_I64:
            SCALAR_INT_LOOP(int64_t, i64, sulfur_math_abs_i64(x, &v),
                            x < 0 ? -x : x); break;
        case SULFUR_MATH_U64:
            SCALAR_INT_LOOP(uint64_t, u64, SULFUR_STATUS_SUCCESS, x); break;
    }
}

#undef SCALAR_FLOAT_LOOP
#undef SCALAR_INT_LOOP

static bool scalar_run(void *raw, bench_backend_id backend, void *raw_be,
                       bench_run_timing *timing, char *error, size_t error_size)
{
    const scalar_ctx *ctx = raw;
    scalar_backend *be = raw_be;
    scalar_slice args = {.ctx = ctx, .backend = be,
                         .sulfur = backend == BENCH_BACKEND_SULFUR_MATH};
    double start = bench_now_seconds();
    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        bench_pool_parallel_for(be->pool, ctx->count, scalar_slice_run, &args);
    } else {
        scalar_slice_run(&args, 0U, ctx->count, 0U);
    }
    timing->total_s = bench_now_seconds() - start;
    timing->compute_host_s = timing->total_s;
    if (atomic_load(&args.failed)) {
        snprintf(error, error_size, "scalar operation failed");
        return false;
    }
    return true;
}

static double scalar_value(const void *data, sulfur_math_type type, uint64_t i)
{
    switch (type) {
        case SULFUR_MATH_F32: return ((const float *)data)[i];
        case SULFUR_MATH_F64: return ((const double *)data)[i];
        case SULFUR_MATH_I32: return ((const int32_t *)data)[i];
        case SULFUR_MATH_U32: return ((const uint32_t *)data)[i];
        case SULFUR_MATH_I64: return (double)((const int64_t *)data)[i];
        case SULFUR_MATH_U64: return (double)((const uint64_t *)data)[i];
    }
    return NAN;
}

static void scalar_verify(void *raw, bench_backend_id backend, void *raw_be,
                          bench_verify_info *verify)
{
    (void)backend;
    const scalar_ctx *ctx = raw;
    const scalar_backend *be = raw_be;
    bool floating = ctx->type == SULFUR_MATH_F32 || ctx->type == SULFUR_MATH_F64;
    double max_error = 0.0;
    for (uint64_t i = 0U; i < ctx->count; ++i) {
        double x = scalar_value(ctx->input, ctx->type, i);
        double expected = x;
        double y = floating ? 0.5 : 500.0;
        switch (ctx->operation) {
            case 0U: expected = fabs(x); break;
            case 1U: expected = fmin(x, y); break;
            case 2U: expected = fmax(x, y); break;
            case 3U: expected = floating ? fmin(1.0, fmax(-1.0, x)) :
                                 fmin(900.0, fmax(100.0, x)); break;
            case 4U: expected = x * 0.75 + y * 0.25; break;
            case 5U: expected = fabs(x - (x + 0.00001)) <=
                                 0.001 + 0.001 * fmax(fabs(x), fabs(x + 0.00001)) ? 1.0 : 0.0;
                     break;
            case 6U: expected = x * (SULFUR_MATH_PI_F64 / 180.0); break;
            case 7U: expected = x * (180.0 / SULFUR_MATH_PI_F64); break;
            case 8U:
                expected = fmod(x + SULFUR_MATH_PI_F64, 2.0 * SULFUR_MATH_PI_F64);
                if (expected < 0.0) expected += 2.0 * SULFUR_MATH_PI_F64;
                expected -= SULFUR_MATH_PI_F64;
                break;
        }
        double actual = scalar_value(be->output, ctx->type, i);
        double err = fabs(expected - actual);
        if (err > max_error) max_error = err;
        double tolerance = floating ?
            ctx->type == SULFUR_MATH_F32 ? 5.0e-5 : 1.0e-12 : 0.0;
        if (!isfinite(actual) || err > tolerance * fmax(1.0, fabs(expected))) {
            verify->passed = false;
            snprintf(verify->summary, sizeof(verify->summary),
                     "mismatch at %llu: expected %.12g, got %.12g",
                     (unsigned long long)i, expected, actual);
            return;
        }
    }
    verify->passed = true;
    verify->max_abs_err = max_error;
    snprintf(verify->summary, sizeof(verify->summary), "max absolute error %.3g", max_error);
}

static void scalar_cleanup(void *raw, bench_backend_id backend, void *raw_be)
{
    (void)raw;
    (void)backend;
    scalar_backend *be = raw_be;
    if (be == NULL) return;
    free(be->output);
    bench_pool_destroy(be->pool);
    free(be);
}

const bench_descriptor *bench_scalar_math_descriptor(void)
{
    static const bench_descriptor descriptor = {
        .name = "scalar-math", .title = "Angular and Scalar Mathematics",
        .discipline = "Numerical Mathematics",
        .size_summary = "small=1M, medium=16M, large=128M, extreme=512M values",
        .prepare = scalar_prepare, .init_backend = scalar_init, .run_once = scalar_run,
        .verify = scalar_verify, .cleanup_backend = scalar_cleanup, .destroy = scalar_destroy,
    };
    return &descriptor;
}
