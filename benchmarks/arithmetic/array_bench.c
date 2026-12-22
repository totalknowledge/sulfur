#include "benchmarks/benchmark.h"
#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "benchmarks/arithmetic/array_f32.inc"
#include "benchmarks/arithmetic/array_f64.inc"
#include "benchmarks/arithmetic/array_i32.inc"
#include "benchmarks/arithmetic/array_u32.inc"
#include "benchmarks/arithmetic/array_i64.inc"
#include "benchmarks/arithmetic/array_u64.inc"

typedef struct array_bench_ctx {
    bench_config cfg;
    sulfur_math_type type;
    uint32_t opcode;
    uint64_t count;
    uint64_t bytes;
    bool integer;
    bool in_place;
    void *a;
    void *b;
} array_bench_ctx;

typedef struct array_bench_be {
    void *out;
    bench_thread_pool *pool;
    raw_vk_context *vk;
    raw_vk_buffer *vk_a;
    raw_vk_buffer *vk_b;
    raw_vk_buffer *vk_out;
    raw_vk_pipeline *vk_pipe;
    sulfur_bench_compute *sc;
    sulfur_buffer *sc_a;
    sulfur_buffer *sc_b;
    sulfur_buffer *sc_out;
    sulfur_bench_pipeline sc_pipe;
    sulfur_math_context *math;
    uint32_t groups;
} array_bench_be;

typedef struct array_push32 {
    uint32_t count;
    uint32_t opcode;
    uint32_t p0;
    uint32_t p1;
} array_push32;

typedef struct array_push64 {
    uint32_t count;
    uint32_t opcode;
    uint64_t p0;
    uint64_t p1;
} array_push64;

typedef struct array_slice_args {
    const array_bench_ctx *ctx;
    void *out;
} array_slice_args;

static const char *const float_ops[] = {
    "add", "sub", "mul", "div", "neg", "abs", "min", "max",
    "scale", "add-scalar", "scalar-div", "clamp", "lerp",
};
static const char *const integer_ops[] = {"add", "sub", "mul", "div"};

static const char *array_type_name(sulfur_math_type type)
{
    switch (type) {
        case SULFUR_MATH_F32: return "FP32";
        case SULFUR_MATH_F64: return "FP64";
        case SULFUR_MATH_I32: return "I32";
        case SULFUR_MATH_U32: return "U32";
        case SULFUR_MATH_I64: return "I64";
        case SULFUR_MATH_U64: return "U64";
        default: return "unknown";
    }
}

static uint64_t array_elem_size(sulfur_math_type type)
{
    return type == SULFUR_MATH_F64 || type == SULFUR_MATH_I64 ||
           type == SULFUR_MATH_U64 ? 8U : 4U;
}

static void array_destroy(void *raw)
{
    array_bench_ctx *ctx = raw;
    if (ctx == NULL) return;
    free(ctx->a);
    free(ctx->b);
    free(ctx);
}

static bool array_prepare(const bench_config *cfg, void **raw, bench_workload_info *info,
                          char *error, size_t error_size, bool integer)
{
    static const uint64_t presets[4] = {
        1000000ULL, 16000000ULL, 128000000ULL, 512000000ULL,
    };
    const uint64_t count = cfg->sort_elements != 0U ? cfg->sort_elements : presets[cfg->size];
    sulfur_math_type type = cfg->data_type_explicit ? cfg->data_type :
        (integer ? SULFUR_MATH_I32 :
         cfg->precision == BENCH_PREC_FP64 ? SULFUR_MATH_F64 : SULFUR_MATH_F32);
    if (integer ? (type == SULFUR_MATH_F32 || type == SULFUR_MATH_F64)
                : (type != SULFUR_MATH_F32 && type != SULFUR_MATH_F64)) {
        snprintf(error, error_size, "data type is not applicable to this array benchmark");
        return false;
    }
    const char *operation = cfg->operation != NULL ? cfg->operation : "add";
    const char *const *operations = integer ? integer_ops : float_ops;
    uint32_t operation_count = integer ? 4U : 13U;
    uint32_t opcode = operation_count;
    for (uint32_t i = 0U; i < operation_count; ++i) {
        if (strcmp(operation, operations[i]) == 0) {
            opcode = i;
            break;
        }
    }
    if (opcode == operation_count) {
        snprintf(error, error_size, "unsupported array operation '%s'", operation);
        return false;
    }
    uint64_t bytes = 0U;
    if (count == 0U || !bench_mul_u64(count, array_elem_size(type), &bytes) ||
        bytes > SIZE_MAX || bytes > UINT64_MAX / 3U) {
        snprintf(error, error_size, "array size overflow");
        return false;
    }
    array_bench_ctx *ctx = calloc(1U, sizeof(*ctx));
    if (ctx == NULL) {
        snprintf(error, error_size, "allocation failed");
        return false;
    }
    ctx->cfg = *cfg;
    ctx->type = type;
    ctx->opcode = opcode;
    ctx->count = count;
    ctx->bytes = bytes;
    ctx->integer = integer;
    ctx->in_place = cfg->in_place;
    ctx->a = malloc((size_t)bytes);
    ctx->b = malloc((size_t)bytes);
    if (ctx->a == NULL || ctx->b == NULL) {
        array_destroy(ctx);
        snprintf(error, error_size, "input allocation failed");
        return false;
    }
    for (uint64_t i = 0U; i < count; ++i) {
        double a = 0.5 + (double)(i % 997U) / 997.0;
        double b = 0.25 + (double)(i % 97U) / 97.0;
        if (!integer) {
            if ((i & 1U) != 0U) a = -a;
            if ((i & 2U) != 0U) b = -b;
        }
        if (integer) {
            a = (double)(i % 31U) + 1.0;
            b = (double)(i % 7U) + 1.0;
            if (type == SULFUR_MATH_U32 || type == SULFUR_MATH_U64) a += 32.0;
            if ((type == SULFUR_MATH_I32 || type == SULFUR_MATH_I64) && (i & 1U)) {
                a = -a;
            }
        }
        switch (type) {
            case SULFUR_MATH_F32:
                ((float *)ctx->a)[i] = (float)a;
                ((float *)ctx->b)[i] = (float)b;
                break;
            case SULFUR_MATH_F64:
                ((double *)ctx->a)[i] = a;
                ((double *)ctx->b)[i] = b;
                break;
            case SULFUR_MATH_I32:
                ((int32_t *)ctx->a)[i] = (int32_t)a;
                ((int32_t *)ctx->b)[i] = (int32_t)b;
                break;
            case SULFUR_MATH_U32:
                ((uint32_t *)ctx->a)[i] = (uint32_t)a;
                ((uint32_t *)ctx->b)[i] = (uint32_t)b;
                break;
            case SULFUR_MATH_I64:
                ((int64_t *)ctx->a)[i] = (int64_t)a;
                ((int64_t *)ctx->b)[i] = (int64_t)b;
                break;
            case SULFUR_MATH_U64:
                ((uint64_t *)ctx->a)[i] = (uint64_t)a;
                ((uint64_t *)ctx->b)[i] = (uint64_t)b;
                break;
        }
    }
    snprintf(info->description, sizeof(info->description), "%llu elements, %s, %s%s",
             (unsigned long long)count, array_type_name(type), operation,
             ctx->in_place ? ", in-place" : "");
    snprintf(info->precision_label, sizeof(info->precision_label), "%s",
             array_type_name(type));
    info->primary_work = (double)count * 1.0e-6;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "MElements/s");
    info->input_host_bytes = bytes * 2U;
    info->output_host_bytes = bytes;
    *raw = ctx;
    return true;
}

static bool array_float_prepare(const bench_config *cfg, void **raw,
                                bench_workload_info *info, char *error, size_t error_size)
{
    return array_prepare(cfg, raw, info, error, error_size, false);
}

static bool array_integer_prepare(const bench_config *cfg, void **raw,
                                  bench_workload_info *info, char *error, size_t error_size)
{
    return array_prepare(cfg, raw, info, error, error_size, true);
}

#define ARRAY_NATIVE_LOOP(TYPE) \
    do { \
        const TYPE *a = ctx->a; \
        const TYPE *b = ctx->b; \
        TYPE *out = args->out; \
        for (uint64_t i = begin; i < end; ++i) { \
            TYPE x = a[i]; \
            TYPE y = b[i]; \
            TYPE v = x; \
            switch (ctx->opcode) { \
                case 0U: v = x + y; break; \
                case 1U: v = x - y; break; \
                case 2U: v = x * y; break; \
                case 3U: v = x / y; break; \
                default: break; \
            } \
            out[i] = v; \
        } \
    } while (false)

#define ARRAY_FLOAT_LOOP(TYPE) \
    do { \
        const TYPE *a = ctx->a; \
        const TYPE *b = ctx->b; \
        TYPE *out = args->out; \
        const TYPE p0 = (TYPE)0.75; \
        const TYPE p1 = (TYPE)1.25; \
        for (uint64_t i = begin; i < end; ++i) { \
            TYPE x = a[i]; \
            TYPE y = b[i]; \
            TYPE v = x; \
            switch (ctx->opcode) { \
                case 0U: v = x + y; break; \
                case 1U: v = x - y; break; \
                case 2U: v = x * y; break; \
                case 3U: v = x / y; break; \
                case 4U: v = -x; break; \
                case 5U: v = x < (TYPE)0 ? -x : x; break; \
                case 6U: v = x < y ? x : y; break; \
                case 7U: v = x > y ? x : y; break; \
                case 8U: v = x * p0; break; \
                case 9U: v = x + p0; break; \
                case 10U: v = p0 / x; break; \
                case 11U: v = x < p0 ? p0 : x > p1 ? p1 : x; break; \
                case 12U: v = x + (y - x) * p0; break; \
                default: break; \
            } \
            out[i] = v; \
        } \
    } while (false)

static void array_native_slice(void *raw, uint64_t begin, uint64_t end, uint32_t worker)
{
    (void)worker;
    array_slice_args *args = raw;
    const array_bench_ctx *ctx = args->ctx;
    switch (ctx->type) {
        case SULFUR_MATH_F32: ARRAY_FLOAT_LOOP(float); break;
        case SULFUR_MATH_F64: ARRAY_FLOAT_LOOP(double); break;
        case SULFUR_MATH_I32: ARRAY_NATIVE_LOOP(int32_t); break;
        case SULFUR_MATH_U32: ARRAY_NATIVE_LOOP(uint32_t); break;
        case SULFUR_MATH_I64: ARRAY_NATIVE_LOOP(int64_t); break;
        case SULFUR_MATH_U64: ARRAY_NATIVE_LOOP(uint64_t); break;
    }
}

#undef ARRAY_NATIVE_LOOP
#undef ARRAY_FLOAT_LOOP

static void array_cleanup_backend(void *raw_ctx, bench_backend_id backend, void *raw_be)
{
    (void)raw_ctx;
    (void)backend;
    array_bench_be *be = raw_be;
    if (be == NULL) return;
    free(be->out);
    bench_pool_destroy(be->pool);
    if (be->vk != NULL) {
        raw_vk_pipeline_destroy(be->vk, be->vk_pipe);
        if (be->vk_out != be->vk_a) raw_vk_buffer_destroy(be->vk, be->vk_out);
        raw_vk_buffer_destroy(be->vk, be->vk_a);
        raw_vk_buffer_destroy(be->vk, be->vk_b);
        raw_vk_destroy(be->vk);
    }
    if (be->sc != NULL) {
        sulfur_bench_pipeline_destroy(&be->sc_pipe);
        if (be->sc_out != be->sc_a) sulfur_buffer_destroy(be->sc_out);
        sulfur_buffer_destroy(be->sc_a);
        sulfur_buffer_destroy(be->sc_b);
        sulfur_bench_compute_destroy(be->sc);
    }
    sulfur_math_context_destroy(be->math);
    free(be);
}

static bool array_shader(sulfur_math_type type, const void **spirv, size_t *size)
{
    switch (type) {
        case SULFUR_MATH_F32:
            *spirv = bench_array_f32_spirv; *size = sizeof(bench_array_f32_spirv); return true;
        case SULFUR_MATH_F64:
            *spirv = bench_array_f64_spirv; *size = sizeof(bench_array_f64_spirv); return true;
        case SULFUR_MATH_I32:
            *spirv = bench_array_i32_spirv; *size = sizeof(bench_array_i32_spirv); return true;
        case SULFUR_MATH_U32:
            *spirv = bench_array_u32_spirv; *size = sizeof(bench_array_u32_spirv); return true;
        case SULFUR_MATH_I64:
            *spirv = bench_array_i64_spirv; *size = sizeof(bench_array_i64_spirv); return true;
        case SULFUR_MATH_U64:
            *spirv = bench_array_u64_spirv; *size = sizeof(bench_array_u64_spirv); return true;
        default: return false;
    }
}

static bool array_init_backend(void *raw_ctx, bench_backend_id backend, void **raw_be,
                               bench_init_info *init, char *skip, size_t skip_size)
{
    const array_bench_ctx *ctx = raw_ctx;
    array_bench_be *be = calloc(1U, sizeof(*be));
    if (be == NULL) {
        snprintf(skip, skip_size, "allocation failed");
        return false;
    }
    be->out = malloc((size_t)ctx->bytes);
    if (be->out == NULL) {
        array_cleanup_backend(raw_ctx, backend, be);
        snprintf(skip, skip_size, "output allocation failed");
        return false;
    }
    init->host_bytes = ctx->bytes;
    const bool wide_float = ctx->type == SULFUR_MATH_F64;
    const bool wide_int = ctx->type == SULFUR_MATH_I64 || ctx->type == SULFUR_MATH_U64;
    const void *spirv = NULL;
    size_t spirv_size = 0U;
    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        be->pool = bench_pool_create(ctx->cfg.threads);
        if (be->pool == NULL) {
            snprintf(skip, skip_size, "thread pool failed");
            goto fail;
        }
    } else if (backend == BENCH_BACKEND_RAW_VULKAN) {
        raw_vk_device_info device;
        if (!raw_vk_create_features(ctx->cfg.gpu_index, wide_float, wide_int,
                                    &be->vk, &device, skip, skip_size)) goto fail;
        uint64_t groups = (ctx->count - 1U) / 256U + 1U;
        if (ctx->count > UINT32_MAX || ctx->bytes > device.max_storage_range ||
            groups > device.max_workgroups[0]) {
            snprintf(skip, skip_size, "array exceeds raw Vulkan device limits");
            goto fail;
        }
        be->groups = (uint32_t)groups;
        if (!array_shader(ctx->type, &spirv, &spirv_size) ||
            !raw_vk_buffer_create(be->vk, ctx->bytes, true, &be->vk_a) ||
            !raw_vk_buffer_create(be->vk, ctx->bytes, true, &be->vk_b)) {
            snprintf(skip, skip_size, "raw Vulkan buffer setup failed");
            goto fail;
        }
        be->vk_out = ctx->in_place ? be->vk_a : NULL;
        if ((!ctx->in_place &&
             !raw_vk_buffer_create(be->vk, ctx->bytes, true, &be->vk_out)) ||
            !raw_vk_pipeline_create(be->vk, spirv, spirv_size, 3U,
                                    array_elem_size(ctx->type) == 8U ?
                                        sizeof(array_push64) : sizeof(array_push32),
                                    &be->vk_pipe)) {
            snprintf(skip, skip_size, "raw Vulkan pipeline setup failed");
            goto fail;
        }
        init->device_bytes = ctx->bytes * (ctx->in_place ? 2U : 3U);
    } else if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        sulfur_device_information device;
        if (!sulfur_bench_compute_create_features(ctx->cfg.gpu_index, wide_float, wide_int,
                                                  &be->sc, &device, skip, skip_size)) goto fail;
        uint64_t groups = (ctx->count - 1U) / 256U + 1U;
        if (ctx->count > UINT32_MAX ||
            ctx->bytes > device.limits.max_storage_buffer_range ||
            groups > device.limits.max_workgroup_count[0]) {
            snprintf(skip, skip_size, "array exceeds Sulfur Compute device limits");
            goto fail;
        }
        be->groups = (uint32_t)groups;
        const sulfur_compute_binding_description bindings[3] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const uint32_t local[3] = {256U, 1U, 1U};
        if (!array_shader(ctx->type, &spirv, &spirv_size) ||
            !sulfur_bench_buffer_create(be->sc, ctx->bytes, &be->sc_a) ||
            !sulfur_bench_buffer_create(be->sc, ctx->bytes, &be->sc_b)) {
            snprintf(skip, skip_size, "Sulfur Compute buffer setup failed");
            goto fail;
        }
        be->sc_out = ctx->in_place ? be->sc_a : NULL;
        if ((!ctx->in_place &&
             !sulfur_bench_buffer_create(be->sc, ctx->bytes, &be->sc_out)) ||
            !sulfur_bench_pipeline_create_features(be->sc, spirv, spirv_size, bindings, 3U,
                                                    array_elem_size(ctx->type) == 8U ?
                                                        sizeof(array_push64) : sizeof(array_push32),
                                                    local, 0U, wide_float, wide_int,
                                                    &be->sc_pipe)) {
            snprintf(skip, skip_size, "Sulfur Compute pipeline setup failed");
            goto fail;
        }
        init->device_bytes = ctx->bytes * (ctx->in_place ? 2U : 3U);
    } else if (backend == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&be->math) != SULFUR_STATUS_SUCCESS) {
            snprintf(skip, skip_size, "Sulfur Math context failed");
            goto fail;
        }
    }
    *raw_be = be;
    return true;
fail:
    array_cleanup_backend(raw_ctx, backend, be);
    return false;
}

#define ARRAY_CALL_FLOAT(SUFFIX, TYPE) \
    do { \
        const TYPE *a = ctx->in_place ? be->out : ctx->a; \
        const TYPE *b = ctx->b; \
        TYPE *out = be->out; \
        TYPE p0 = (TYPE)0.75; \
        TYPE p1 = (TYPE)1.25; \
        switch (ctx->opcode) { \
            case 0U: status = sulfur_array_add_##SUFFIX(be->math, a, b, out, ctx->count); break; \
            case 1U: status = sulfur_array_sub_##SUFFIX(be->math, a, b, out, ctx->count); break; \
            case 2U: status = sulfur_array_mul_##SUFFIX(be->math, a, b, out, ctx->count); break; \
            case 3U: status = sulfur_array_div_##SUFFIX(be->math, a, b, out, ctx->count); break; \
            case 4U: status = sulfur_array_neg_##SUFFIX(be->math, a, out, ctx->count); break; \
            case 5U: status = sulfur_array_abs_##SUFFIX(be->math, a, out, ctx->count); break; \
            case 6U: status = sulfur_array_min_##SUFFIX(be->math, a, b, out, ctx->count); break; \
            case 7U: status = sulfur_array_max_##SUFFIX(be->math, a, b, out, ctx->count); break; \
            case 8U: status = sulfur_array_scale_##SUFFIX(be->math, a, p0, out, ctx->count); break; \
            case 9U: status = sulfur_array_add_scalar_##SUFFIX(be->math, a, p0, out, ctx->count); break; \
            case 10U: status = sulfur_array_scalar_div_##SUFFIX(be->math, p0, a, out, ctx->count); break; \
            case 11U: status = sulfur_array_clamp_##SUFFIX(be->math, a, p0, p1, out, ctx->count); break; \
            case 12U: status = sulfur_array_lerp_##SUFFIX(be->math, a, b, p0, out, ctx->count); break; \
        } \
    } while (false)

#define ARRAY_CALL_INT(SUFFIX, TYPE) \
    do { \
        const TYPE *a = ctx->in_place ? be->out : ctx->a; \
        const TYPE *b = ctx->b; \
        TYPE *out = be->out; \
        switch (ctx->opcode) { \
            case 0U: status = sulfur_array_add_##SUFFIX(be->math, a, b, out, ctx->count); break; \
            case 1U: status = sulfur_array_sub_##SUFFIX(be->math, a, b, out, ctx->count); break; \
            case 2U: status = sulfur_array_mul_##SUFFIX(be->math, a, b, out, ctx->count); break; \
            case 3U: status = sulfur_array_div_##SUFFIX(be->math, a, b, out, ctx->count); break; \
        } \
    } while (false)

static bool array_run_once(void *raw_ctx, bench_backend_id backend, void *raw_be,
                           bench_run_timing *timing, char *error, size_t error_size)
{
    const array_bench_ctx *ctx = raw_ctx;
    array_bench_be *be = raw_be;
    double start = bench_now_seconds();
    if (backend == BENCH_BACKEND_NATIVE_SINGLE || backend == BENCH_BACKEND_NATIVE_MULTI) {
        array_bench_ctx in_place_ctx = *ctx;
        if (ctx->in_place) {
            memcpy(be->out, ctx->a, (size_t)ctx->bytes);
            in_place_ctx.a = be->out;
        }
        array_slice_args args = {.ctx = &in_place_ctx, .out = be->out};
        if (backend == BENCH_BACKEND_NATIVE_MULTI) {
            bench_pool_parallel_for(be->pool, ctx->count, array_native_slice, &args);
        } else {
            array_native_slice(&args, 0U, ctx->count, 0U);
        }
        timing->total_s = bench_now_seconds() - start;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    array_push32 push32 = {.count = (uint32_t)ctx->count, .opcode = ctx->opcode};
    array_push64 push64 = {.count = (uint32_t)ctx->count, .opcode = ctx->opcode};
    if (ctx->type == SULFUR_MATH_F32) {
        float p0 = 0.75f, p1 = 1.25f;
        memcpy(&push32.p0, &p0, sizeof(p0));
        memcpy(&push32.p1, &p1, sizeof(p1));
    } else if (ctx->type == SULFUR_MATH_F64) {
        double p0 = 0.75, p1 = 1.25;
        memcpy(&push64.p0, &p0, sizeof(p0));
        memcpy(&push64.p1, &p1, sizeof(p1));
    }
    const bool wide = array_elem_size(ctx->type) == 8U;
    const void *push = wide ? (const void *)&push64 : (const void *)&push32;
    uint32_t push_size = wide ? sizeof(push64) : sizeof(push32);
    if (backend == BENCH_BACKEND_RAW_VULKAN) {
        if (!raw_vk_upload(be->vk, be->vk_a, ctx->a, ctx->bytes, &timing->upload_s) ||
            !raw_vk_upload(be->vk, be->vk_b, ctx->b, ctx->bytes, &timing->upload_s)) {
            snprintf(error, error_size, "raw Vulkan upload failed");
            return false;
        }
        raw_vk_buffer *buffers[3] = {be->vk_a, be->vk_b, be->vk_out};
        const raw_vk_dispatch_step step = {
            .pipeline = be->vk_pipe, .buffers = buffers, .buffer_count = 3U,
            .push_constants = push, .push_constant_size = push_size,
            .workgroups = {be->groups, 1U, 1U},
        };
        if (!raw_vk_execute_steps(be->vk, &step, 1U, &timing->compute_host_s,
                                  &timing->compute_device_s) ||
            !raw_vk_readback(be->vk, be->vk_out, be->out, ctx->bytes,
                             &timing->readback_s)) {
            snprintf(error, error_size, "raw Vulkan dispatch or readback failed");
            return false;
        }
        timing->has_device_time = raw_vk_info(be->vk)->supports_timestamps;
        timing->total_s = bench_now_seconds() - start;
        return true;
    }
    if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (!sulfur_bench_upload(be->sc, be->sc_a, ctx->a, ctx->bytes,
                                 &timing->upload_s) ||
            !sulfur_bench_upload(be->sc, be->sc_b, ctx->b, ctx->bytes,
                                 &timing->upload_s)) {
            snprintf(error, error_size, "Sulfur Compute upload failed");
            return false;
        }
        sulfur_buffer *buffers[3] = {be->sc_a, be->sc_b, be->sc_out};
        uint64_t sizes[3] = {ctx->bytes, ctx->bytes, ctx->bytes};
        const sulfur_bench_step step = {
            .pipe = &be->sc_pipe, .buffers = buffers, .sizes = sizes,
            .buffer_count = 3U, .push_constants = push,
            .push_constant_size = push_size, .workgroups = {be->groups, 1U, 1U},
        };
        if (!sulfur_bench_execute_steps(&step, 1U, &timing->compute_host_s,
                                        &timing->compute_device_s, &timing->has_device_time) ||
            !sulfur_bench_readback(be->sc, be->sc_out, be->out, ctx->bytes,
                                   &timing->readback_s)) {
            snprintf(error, error_size, "Sulfur Compute dispatch or readback failed");
            return false;
        }
        timing->total_s = bench_now_seconds() - start;
        return true;
    }
    if (ctx->in_place) memcpy(be->out, ctx->a, (size_t)ctx->bytes);
    sulfur_status status = SULFUR_STATUS_INVALID_ARGUMENT;
    switch (ctx->type) {
        case SULFUR_MATH_F32: ARRAY_CALL_FLOAT(f32, float); break;
        case SULFUR_MATH_F64: ARRAY_CALL_FLOAT(f64, double); break;
        case SULFUR_MATH_I32: ARRAY_CALL_INT(i32, int32_t); break;
        case SULFUR_MATH_U32: ARRAY_CALL_INT(u32, uint32_t); break;
        case SULFUR_MATH_I64: ARRAY_CALL_INT(i64, int64_t); break;
        case SULFUR_MATH_U64: ARRAY_CALL_INT(u64, uint64_t); break;
    }
    timing->total_s = bench_now_seconds() - start;
    timing->compute_host_s = timing->total_s;
    if (status != SULFUR_STATUS_SUCCESS) {
        snprintf(error, error_size, "Sulfur Math array operation: %s",
                 sulfur_status_string(status));
        return false;
    }
    bench_apply_sulfur_diag(be->math, timing);
    return true;
}

#undef ARRAY_CALL_FLOAT
#undef ARRAY_CALL_INT

static double array_value(const void *data, sulfur_math_type type, uint64_t index)
{
    switch (type) {
        case SULFUR_MATH_F32: return ((const float *)data)[index];
        case SULFUR_MATH_F64: return ((const double *)data)[index];
        case SULFUR_MATH_I32: return ((const int32_t *)data)[index];
        case SULFUR_MATH_U32: return ((const uint32_t *)data)[index];
        case SULFUR_MATH_I64: return (double)((const int64_t *)data)[index];
        case SULFUR_MATH_U64: return (double)((const uint64_t *)data)[index];
    }
    return NAN;
}

static void array_verify(void *raw_ctx, bench_backend_id backend, void *raw_be,
                         bench_verify_info *verify)
{
    (void)backend;
    const array_bench_ctx *ctx = raw_ctx;
    const array_bench_be *be = raw_be;
    double max_error = 0.0;
    for (uint64_t i = 0U; i < ctx->count; ++i) {
        double a = array_value(ctx->a, ctx->type, i);
        double b = array_value(ctx->b, ctx->type, i);
        double expected = a;
        switch (ctx->opcode) {
            case 0U: expected = a + b; break;
            case 1U: expected = a - b; break;
            case 2U: expected = a * b; break;
            case 3U: expected = ctx->integer ? trunc(a / b) : a / b; break;
            case 4U: expected = -a; break;
            case 5U: expected = fabs(a); break;
            case 6U: expected = fmin(a, b); break;
            case 7U: expected = fmax(a, b); break;
            case 8U: expected = a * 0.75; break;
            case 9U: expected = a + 0.75; break;
            case 10U: expected = 0.75 / a; break;
            case 11U: expected = fmin(1.25, fmax(0.75, a)); break;
            case 12U: expected = a + (b - a) * 0.75; break;
        }
        double actual = array_value(be->out, ctx->type, i);
        double error = fabs(actual - expected);
        if (error > max_error) max_error = error;
        double tolerance = ctx->integer ? 0.0 :
            ctx->type == SULFUR_MATH_F32 ? 2.0e-5 : 2.0e-12;
        if (!isfinite(actual) || error > tolerance * fmax(1.0, fabs(expected))) {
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

const bench_descriptor *bench_array_float_descriptor(void)
{
    static const bench_descriptor descriptor = {
        .name = "array-float", .title = "Floating-Point Array Arithmetic",
        .discipline = "Parallel Algorithms",
        .size_summary = "small=1M, medium=16M, large=128M, extreme=512M elements",
        .prepare = array_float_prepare, .init_backend = array_init_backend,
        .run_once = array_run_once, .verify = array_verify,
        .cleanup_backend = array_cleanup_backend, .destroy = array_destroy,
    };
    return &descriptor;
}

const bench_descriptor *bench_array_integer_descriptor(void)
{
    static const bench_descriptor descriptor = {
        .name = "array-integer", .title = "Integer Array Arithmetic",
        .discipline = "Parallel Algorithms",
        .size_summary = "small=1M, medium=16M, large=128M, extreme=512M elements",
        .prepare = array_integer_prepare, .init_backend = array_init_backend,
        .run_once = array_run_once, .verify = array_verify,
        .cleanup_backend = array_cleanup_backend, .destroy = array_destroy,
    };
    return &descriptor;
}
