#include "benchmarks/benchmark.h"
#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "benchmarks/reduction/integer_reduce_i32.inc"
#include "benchmarks/reduction/integer_reduce_u32.inc"
#include "benchmarks/reduction/integer_reduce_i64.inc"
#include "benchmarks/reduction/integer_reduce_u64.inc"

typedef struct integer_bench {
    bench_config cfg;
    sulfur_math_type type;
    bool signed_type;
    uint32_t operation;
    uint64_t count;
    uint64_t bytes;
    uint32_t groups;
    uint64_t partial_bytes;
    void *input;
    uint64_t expected;
} integer_bench;

typedef struct integer_backend {
    const integer_bench *bench;
    uint64_t result;
    uint64_t *thread_results;
    bench_thread_pool *pool;
    void *partials;
    raw_vk_context *raw;
    raw_vk_buffer *raw_in;
    raw_vk_buffer *raw_out;
    raw_vk_pipeline *raw_pipe;
    sulfur_bench_compute *compute;
    sulfur_buffer *compute_in;
    sulfur_buffer *compute_out;
    sulfur_bench_pipeline compute_pipe;
    sulfur_math_context *math;
} integer_backend;

typedef struct integer_push {
    uint32_t count;
    uint32_t opcode;
    uint32_t workgroups;
    uint32_t pad;
} integer_push;

static bool integer_wide(sulfur_math_type type)
{
    return type == SULFUR_MATH_I64 || type == SULFUR_MATH_U64;
}

static uint64_t integer_at(const void *values, sulfur_math_type type, uint64_t index)
{
    switch (type) {
        case SULFUR_MATH_I32: return (uint64_t)(int64_t)((const int32_t *)values)[index];
        case SULFUR_MATH_U32: return ((const uint32_t *)values)[index];
        case SULFUR_MATH_I64: return (uint64_t)((const int64_t *)values)[index];
        case SULFUR_MATH_U64: return ((const uint64_t *)values)[index];
        default: return 0;
    }
}

static uint64_t integer_combine(uint64_t a, uint64_t b, uint32_t operation,
                                bool signed_type)
{
    if (operation == 0U) return a + b;
    if (signed_type) {
        if (operation == 1U) return (int64_t)a < (int64_t)b ? a : b;
        return (int64_t)a > (int64_t)b ? a : b;
    }
    if (operation == 1U) return a < b ? a : b;
    return a > b ? a : b;
}

static uint64_t integer_slice(const integer_bench *bench, uint64_t begin, uint64_t end)
{
    uint64_t result = bench->operation == 0U ? 0 : integer_at(bench->input, bench->type, 0U);
    for (uint64_t i = begin; i < end; ++i) {
        result = integer_combine(result, integer_at(bench->input, bench->type, i),
                                 bench->operation, bench->signed_type);
    }
    return result;
}

static void integer_native_slice(void *raw, uint64_t begin, uint64_t end, uint32_t worker)
{
    integer_backend *be = raw;
    be->thread_results[worker] = integer_slice(be->bench, begin, end);
}

static bool integer_prepare(const bench_config *cfg, void **out, bench_workload_info *info,
                            char *error, size_t error_size)
{
    static const uint64_t sizes[4] = {
        1000000ULL, 16000000ULL, 128000000ULL, 512000000ULL,
    };
    sulfur_math_type type = cfg->data_type_explicit ? cfg->data_type : SULFUR_MATH_I32;
    if (type != SULFUR_MATH_I32 && type != SULFUR_MATH_U32 &&
        type != SULFUR_MATH_I64 && type != SULFUR_MATH_U64) {
        snprintf(error, error_size, "descriptive-integer requires an integer data type");
        return false;
    }
    const char *operation = cfg->operation == NULL ? "sum" : cfg->operation;
    uint32_t opcode = strcmp(operation, "sum") == 0 ? 0U :
                      strcmp(operation, "min") == 0 ? 1U :
                      strcmp(operation, "max") == 0 ? 2U : 3U;
    if (opcode == 3U) {
        snprintf(error, error_size, "unsupported descriptive-integer operation '%s'", operation);
        return false;
    }
    uint64_t count = cfg->reduction_elements == 0U ? sizes[cfg->size] : cfg->reduction_elements;
    uint64_t bytes = 0U;
    if (count == 0U || !bench_mul_u64(count, integer_wide(type) ? 8U : 4U, &bytes) ||
        bytes > SIZE_MAX) {
        snprintf(error, error_size, "integer reduction size overflow");
        return false;
    }
    integer_bench *bench = calloc(1U, sizeof(*bench));
    if (bench == NULL) {
        snprintf(error, error_size, "allocation failed");
        return false;
    }
    bench->cfg = *cfg;
    bench->type = type;
    bench->signed_type = type == SULFUR_MATH_I32 || type == SULFUR_MATH_I64;
    bench->operation = opcode;
    bench->count = count;
    bench->bytes = bytes;
    uint64_t groups = (count - 1U) / 256U + 1U;
    bench->groups = groups > 256U ? 256U : (uint32_t)groups;
    bench->partial_bytes = (uint64_t)bench->groups * (integer_wide(type) ? 8U : 4U);
    bench->input = malloc((size_t)bytes);
    if (bench->input == NULL) {
        free(bench);
        snprintf(error, error_size, "input allocation failed");
        return false;
    }
    for (uint64_t i = 0U; i < count; ++i) {
        uint64_t value = bench->signed_type ?
            (uint64_t)((int64_t)(i % 3U) - 1) : i % 3U;
        if (opcode != 0U && i == 0U) {
            value = bench->signed_type ?
                (uint64_t)(type == SULFUR_MATH_I32 ? (int64_t)INT32_MIN : INT64_MIN) : 0U;
        } else if (opcode != 0U && i == 1U) {
            value = type == SULFUR_MATH_I32 ? INT32_MAX :
                    type == SULFUR_MATH_U32 ? UINT32_MAX :
                    type == SULFUR_MATH_I64 ? INT64_MAX : UINT64_MAX;
        }
        switch (type) {
            case SULFUR_MATH_I32: ((int32_t *)bench->input)[i] = (int32_t)value; break;
            case SULFUR_MATH_U32: ((uint32_t *)bench->input)[i] = (uint32_t)value; break;
            case SULFUR_MATH_I64: ((int64_t *)bench->input)[i] = (int64_t)value; break;
            case SULFUR_MATH_U64: ((uint64_t *)bench->input)[i] = (uint64_t)value; break;
            default: break;
        }
    }
    bench->expected = integer_slice(bench, 0U, count);
    snprintf(info->description, sizeof(info->description), "%llu elements, %s, %s",
             (unsigned long long)count,
             type == SULFUR_MATH_I32 ? "I32" : type == SULFUR_MATH_U32 ? "U32" :
             type == SULFUR_MATH_I64 ? "I64" : "U64", operation);
    snprintf(info->precision_label, sizeof(info->precision_label), "%s",
             type == SULFUR_MATH_I32 ? "I32" : type == SULFUR_MATH_U32 ? "U32" :
             type == SULFUR_MATH_I64 ? "I64" : "U64");
    info->primary_work = (double)count * 1.0e-6;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "MElements/s");
    info->input_host_bytes = bytes;
    info->output_host_bytes = integer_wide(type) ? 8U : 4U;
    *out = bench;
    return true;
}

static void integer_destroy(void *raw)
{
    integer_bench *bench = raw;
    if (bench == NULL) return;
    free(bench->input);
    free(bench);
}

static void integer_cleanup(void *raw, bench_backend_id kind, void *pointer)
{
    (void)raw;
    (void)kind;
    integer_backend *be = pointer;
    if (be == NULL) return;
    if (be->raw != NULL) {
        raw_vk_pipeline_destroy(be->raw, be->raw_pipe);
        raw_vk_buffer_destroy(be->raw, be->raw_in);
        raw_vk_buffer_destroy(be->raw, be->raw_out);
        raw_vk_destroy(be->raw);
    }
    if (be->compute != NULL) {
        sulfur_bench_pipeline_destroy(&be->compute_pipe);
        sulfur_buffer_destroy(be->compute_in);
        sulfur_buffer_destroy(be->compute_out);
        sulfur_bench_compute_destroy(be->compute);
    }
    sulfur_math_context_destroy(be->math);
    bench_pool_destroy(be->pool);
    free(be->thread_results);
    free(be->partials);
    free(be);
}

static void integer_spirv(sulfur_math_type type, const void **data, size_t *size)
{
    switch (type) {
        case SULFUR_MATH_I32:
            *data = bench_integer_reduce_i32_spirv;
            *size = sizeof(bench_integer_reduce_i32_spirv); break;
        case SULFUR_MATH_U32:
            *data = bench_integer_reduce_u32_spirv;
            *size = sizeof(bench_integer_reduce_u32_spirv); break;
        case SULFUR_MATH_I64:
            *data = bench_integer_reduce_i64_spirv;
            *size = sizeof(bench_integer_reduce_i64_spirv); break;
        case SULFUR_MATH_U64:
            *data = bench_integer_reduce_u64_spirv;
            *size = sizeof(bench_integer_reduce_u64_spirv); break;
        default: *data = NULL; *size = 0U; break;
    }
}

static bool integer_init(void *raw, bench_backend_id kind, void **pointer,
                         bench_init_info *info, char *reason, size_t reason_size)
{
    const integer_bench *bench = raw;
    integer_backend *be = calloc(1U, sizeof(*be));
    if (be == NULL) {
        snprintf(reason, reason_size, "backend allocation failed");
        return false;
    }
    be->bench = bench;
    if (kind == BENCH_BACKEND_NATIVE_SINGLE || kind == BENCH_BACKEND_NATIVE_MULTI) {
        if (kind == BENCH_BACKEND_NATIVE_MULTI) be->pool = bench_pool_create(bench->cfg.threads);
        uint32_t workers = be->pool == NULL ? 1U : bench_pool_size(be->pool);
        be->thread_results = calloc(workers, sizeof(*be->thread_results));
        if (be->thread_results == NULL ||
            (kind == BENCH_BACKEND_NATIVE_MULTI && be->pool == NULL)) {
            snprintf(reason, reason_size, "worker allocation failed");
            goto fail;
        }
    } else if (kind == BENCH_BACKEND_RAW_VULKAN || kind == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (bench->count > UINT32_MAX) {
            snprintf(reason, reason_size, "element count exceeds shader limit");
            goto fail;
        }
        be->partials = malloc((size_t)bench->partial_bytes);
        if (be->partials == NULL) {
            snprintf(reason, reason_size, "partial allocation failed");
            goto fail;
        }
        const void *spirv = NULL;
        size_t spirv_size = 0U;
        integer_spirv(bench->type, &spirv, &spirv_size);
        bool wide = integer_wide(bench->type);
        if (kind == BENCH_BACKEND_RAW_VULKAN) {
            raw_vk_device_info device;
            if (!raw_vk_create_features(bench->cfg.gpu_index, false, wide, &be->raw,
                                        &device, reason, reason_size)) goto fail;
            if (bench->bytes > device.max_storage_range ||
                bench->partial_bytes > device.max_storage_range ||
                !raw_vk_buffer_create(be->raw, bench->bytes, true, &be->raw_in) ||
                !raw_vk_buffer_create(be->raw, bench->partial_bytes, true, &be->raw_out) ||
                !raw_vk_pipeline_create(be->raw, spirv, spirv_size, 2U,
                                        sizeof(integer_push), &be->raw_pipe)) {
                snprintf(reason, reason_size, "raw Vulkan setup unsupported");
                goto fail;
            }
        } else {
            sulfur_device_information device;
            if (!sulfur_bench_compute_create_features(bench->cfg.gpu_index, false, wide,
                                                      &be->compute, &device,
                                                      reason, reason_size)) goto fail;
            const sulfur_compute_binding_description bindings[2] = {
                {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                 .access = SULFUR_COMPUTE_READ},
                {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                 .access = SULFUR_COMPUTE_WRITE},
            };
            const uint32_t local[3] = {256U, 1U, 1U};
            if (bench->bytes > device.limits.max_storage_buffer_range ||
                bench->partial_bytes > device.limits.max_storage_buffer_range ||
                !sulfur_bench_buffer_create(be->compute, bench->bytes, &be->compute_in) ||
                !sulfur_bench_buffer_create(be->compute, bench->partial_bytes, &be->compute_out) ||
                !sulfur_bench_pipeline_create_features(be->compute, spirv, spirv_size,
                                                       bindings, 2U, sizeof(integer_push),
                                                       local, 0U, false, wide,
                                                       &be->compute_pipe)) {
                snprintf(reason, reason_size, "Sulfur Compute setup unsupported");
                goto fail;
            }
        }
        info->device_bytes = bench->bytes + bench->partial_bytes;
        info->host_bytes = bench->partial_bytes;
    } else {
        if (sulfur_math_context_create(&be->math) != SULFUR_STATUS_SUCCESS) {
            snprintf(reason, reason_size, "Math context creation failed");
            goto fail;
        }
    }
    *pointer = be;
    return true;
fail:
    integer_cleanup(raw, kind, be);
    return false;
}

#define INTEGER_MATH_CALL(SUFFIX, TYPE) \
    do { \
        TYPE value = 0; \
        if (bench->operation == 0U) \
            status = sulfur_reduce_sum_##SUFFIX(be->math, bench->input, bench->count, &value); \
        else if (bench->operation == 1U) \
            status = sulfur_reduce_min_##SUFFIX(be->math, bench->input, bench->count, &value); \
        else \
            status = sulfur_reduce_max_##SUFFIX(be->math, bench->input, bench->count, &value); \
        be->result = value; \
    } while (false)

static bool integer_run(void *raw, bench_backend_id kind, void *pointer,
                        bench_run_timing *timing, char *error, size_t error_size)
{
    const integer_bench *bench = raw;
    integer_backend *be = pointer;
    double start = bench_now_seconds();
    if (kind == BENCH_BACKEND_NATIVE_SINGLE || kind == BENCH_BACKEND_NATIVE_MULTI) {
        if (kind == BENCH_BACKEND_NATIVE_MULTI)
            bench_pool_parallel_for(be->pool, bench->count, integer_native_slice, be);
        else integer_native_slice(be, 0U, bench->count, 0U);
        uint32_t workers = be->pool == NULL ? 1U : bench_pool_size(be->pool);
        uint64_t result = bench->operation == 0U ? 0 : integer_at(bench->input, bench->type, 0U);
        for (uint32_t i = 0U; i < workers; ++i)
            result = integer_combine(result, be->thread_results[i], bench->operation,
                                     bench->signed_type);
        be->result = result;
        timing->total_s = bench_now_seconds() - start;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    if (kind == BENCH_BACKEND_RAW_VULKAN || kind == BENCH_BACKEND_SULFUR_COMPUTE) {
        integer_push push = {(uint32_t)bench->count, bench->operation, bench->groups, 0U};
        bool success;
        if (kind == BENCH_BACKEND_RAW_VULKAN) {
            raw_vk_buffer *buffers[2] = {be->raw_in, be->raw_out};
            const raw_vk_dispatch_step step = {
                .pipeline = be->raw_pipe, .buffers = buffers, .buffer_count = 2U,
                .push_constants = &push, .push_constant_size = sizeof(push),
                .workgroups = {bench->groups, 1U, 1U},
            };
            success = raw_vk_upload(be->raw, be->raw_in, bench->input, bench->bytes,
                                    &timing->upload_s) &&
                      raw_vk_execute_steps(be->raw, &step, 1U, &timing->compute_host_s,
                                           &timing->compute_device_s) &&
                      raw_vk_readback(be->raw, be->raw_out, be->partials,
                                      bench->partial_bytes, &timing->readback_s);
            timing->has_device_time = raw_vk_info(be->raw)->supports_timestamps;
        } else {
            sulfur_buffer *buffers[2] = {be->compute_in, be->compute_out};
            uint64_t sizes[2] = {bench->bytes, bench->partial_bytes};
            const sulfur_bench_step step = {
                .pipe = &be->compute_pipe, .buffers = buffers, .sizes = sizes,
                .buffer_count = 2U, .push_constants = &push,
                .push_constant_size = sizeof(push), .workgroups = {bench->groups, 1U, 1U},
            };
            success = sulfur_bench_upload(be->compute, be->compute_in, bench->input,
                                          bench->bytes, &timing->upload_s) &&
                      sulfur_bench_execute_steps(&step, 1U, &timing->compute_host_s,
                                                 &timing->compute_device_s,
                                                 &timing->has_device_time) &&
                      sulfur_bench_readback(be->compute, be->compute_out, be->partials,
                                            bench->partial_bytes, &timing->readback_s);
        }
        if (!success) {
            snprintf(error, error_size, "integer reduction GPU execution failed");
            return false;
        }
        uint64_t result = bench->operation == 0U ? 0 : integer_at(bench->input, bench->type, 0U);
        for (uint32_t i = 0U; i < bench->groups; ++i)
            result = integer_combine(result, integer_at(be->partials, bench->type, i),
                                     bench->operation, bench->signed_type);
        be->result = result;
        timing->total_s = bench_now_seconds() - start;
        return true;
    }
    sulfur_status status = SULFUR_STATUS_INVALID_ARGUMENT;
    switch (bench->type) {
        case SULFUR_MATH_I32: INTEGER_MATH_CALL(i32, int32_t); break;
        case SULFUR_MATH_U32: INTEGER_MATH_CALL(u32, uint32_t); break;
        case SULFUR_MATH_I64: INTEGER_MATH_CALL(i64, int64_t); break;
        case SULFUR_MATH_U64: INTEGER_MATH_CALL(u64, uint64_t); break;
        default: break;
    }
    timing->total_s = bench_now_seconds() - start;
    timing->compute_host_s = timing->total_s;
    if (status != SULFUR_STATUS_SUCCESS) {
        snprintf(error, error_size, "Sulfur Math integer reduction: %s",
                 sulfur_status_string(status));
        return false;
    }
    bench_apply_sulfur_diag(be->math, timing);
    return true;
}

#undef INTEGER_MATH_CALL

static void integer_verify(void *raw, bench_backend_id kind, void *pointer,
                           bench_verify_info *verify)
{
    (void)kind;
    const integer_bench *bench = raw;
    const integer_backend *be = pointer;
    verify->passed = be->result == bench->expected;
    verify->max_abs_err = verify->passed ? 0.0 : 1.0;
    snprintf(verify->summary, sizeof(verify->summary),
             "exact integer reduction %s", verify->passed ? "matched" : "mismatched");
}

const bench_descriptor *bench_descriptive_integer_descriptor(void)
{
    static const bench_descriptor descriptor = {
        .name = "descriptive-integer", .title = "Integer Descriptive Statistics",
        .discipline = "Statistics",
        .size_summary = "small=1M, medium=16M, large=128M, extreme=512M elements",
        .prepare = integer_prepare, .init_backend = integer_init, .run_once = integer_run,
        .verify = integer_verify, .cleanup_backend = integer_cleanup,
        .destroy = integer_destroy,
    };
    return &descriptor;
}
