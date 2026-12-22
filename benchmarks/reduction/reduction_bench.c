#include "benchmarks/benchmark.h"
#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "benchmarks/reduction/reduce_op_fp32.inc"
#include "benchmarks/reduction/reduce_op_fp64.inc"
#include "benchmarks/reduction/reduce_dot_fp32.inc"
#include "benchmarks/reduction/reduce_dot_fp64.inc"

typedef struct reduction_bench {
    bench_config cfg;
    uint64_t count;
    uint64_t bytes;
    uint64_t partial_bytes;
    uint32_t groups;
    bool wide;
    void *a;
    void *b;
    long double reference;
} reduction_bench;

typedef struct reduction_backend {
    const reduction_bench *bench;
    long double result;
    long double *thread_results;
    void *partials;
    bench_thread_pool *pool;
    raw_vk_context *raw;
    raw_vk_buffer *raw_a;
    raw_vk_buffer *raw_b;
    raw_vk_buffer *raw_out;
    raw_vk_pipeline *raw_pipeline;
    sulfur_bench_compute *compute;
    sulfur_buffer *compute_a;
    sulfur_buffer *compute_b;
    sulfur_buffer *compute_out;
    sulfur_bench_pipeline compute_pipeline;
    sulfur_math_context *math;
} reduction_backend;

typedef struct reduction_push {
    uint32_t count;
    uint32_t opcode;
    uint32_t workgroups;
    uint32_t pad;
} reduction_push;

static const char *reduction_name(bench_reduction_op op)
{
    switch (op) {
        case BENCH_REDUCE_SUM: return "sum";
        case BENCH_REDUCE_MIN: return "min";
        case BENCH_REDUCE_MAX: return "max";
        case BENCH_REDUCE_DOT: return "dot";
        case BENCH_REDUCE_MEAN: return "mean";
        case BENCH_REDUCE_PRODUCT: return "product";
        default: return "unknown";
    }
}

static long double reduction_slice(const reduction_bench *bench, uint64_t first, uint64_t end)
{
    const bench_reduction_op op = bench->cfg.reduction_op;
    long double value = 0.0L;
    if (op == BENCH_REDUCE_MIN) value = INFINITY;
    if (op == BENCH_REDUCE_MAX) value = -INFINITY;
    if (op == BENCH_REDUCE_PRODUCT) value = 1.0L;
    for (uint64_t i = first; i < end; ++i) {
        const long double a = bench->wide ? ((const double *)bench->a)[i] :
                                             ((const float *)bench->a)[i];
        const long double b = op == BENCH_REDUCE_DOT
            ? (bench->wide ? ((const double *)bench->b)[i] : ((const float *)bench->b)[i])
            : 0.0L;
        if (op == BENCH_REDUCE_SUM || op == BENCH_REDUCE_MEAN) value += a;
        else if (op == BENCH_REDUCE_PRODUCT) value *= a;
        else if (op == BENCH_REDUCE_MIN) value = fminl(value, a);
        else if (op == BENCH_REDUCE_MAX) value = fmaxl(value, a);
        else value += a * b;
    }
    return value;
}

static void reduction_native_slice(void *raw, uint64_t first, uint64_t end, uint32_t worker)
{
    reduction_backend *backend = raw;
    backend->thread_results[worker] = reduction_slice(backend->bench, first, end);
}

static bool reduction_prepare(const bench_config *cfg, void **raw, bench_workload_info *info,
                              char *error, size_t error_size)
{
    static const uint64_t presets[4] = {1000000U, 16000000U, 128000000U, 512000000U};
    const uint64_t count = cfg->reduction_elements != 0U ? cfg->reduction_elements :
                           presets[cfg->size];
    const bool wide = cfg->precision == BENCH_PREC_FP64;
    uint64_t bytes = 0U;
    if (!bench_mul_u64(count, wide ? sizeof(double) : sizeof(float), &bytes) ||
        bytes > SIZE_MAX) {
        snprintf(error, error_size, "reduction input size overflow");
        return false;
    }
    reduction_bench *bench = calloc(1U, sizeof(*bench));
    if (bench == NULL) return false;
    bench->cfg = *cfg;
    bench->count = count;
    bench->wide = wide;
    bench->bytes = bytes;
    const uint64_t groups = (count - 1U) / 256U + 1U;
    bench->groups = groups > 256U ? 256U : (uint32_t)groups;
    bench->partial_bytes = (uint64_t)bench->groups * (wide ? sizeof(double) : sizeof(float));
    bench->a = malloc((size_t)bytes);
    if (cfg->reduction_op == BENCH_REDUCE_DOT) bench->b = malloc((size_t)bytes);
    if (bench->a == NULL || (cfg->reduction_op == BENCH_REDUCE_DOT && bench->b == NULL)) {
        free(bench->a); free(bench->b); free(bench);
        snprintf(error, error_size, "reduction host allocation failed");
        return false;
    }
    uint64_t seed = cfg->seed ^ 0x524544554345ULL;
    for (uint64_t i = 0U; i < count; ++i) {
        const double a = cfg->reduction_op == BENCH_REDUCE_PRODUCT
            ? (i % 4096U == 0U ? 2.0 : i % 4096U == 1U ? 0.5 : 1.0)
            : (bench_rand_unit(&seed) - 0.5) * 2.0;
        const double b = (bench_rand_unit(&seed) - 0.5) * 2.0;
        if (wide) {
            ((double *)bench->a)[i] = a;
            if (bench->b != NULL) ((double *)bench->b)[i] = b;
        } else {
            ((float *)bench->a)[i] = (float)a;
            if (bench->b != NULL) ((float *)bench->b)[i] = (float)b;
        }
    }
    bench->reference = reduction_slice(bench, 0U, count);
    if (cfg->reduction_op == BENCH_REDUCE_MEAN) bench->reference /= (long double)count;
    snprintf(info->description, sizeof(info->description), "%llu elements, %s",
             (unsigned long long)count, reduction_name(cfg->reduction_op));
    snprintf(info->precision_label, sizeof(info->precision_label), "%s", wide ? "FP64" : "FP32");
    info->primary_work = (double)count / 1.0e6;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "MElements/s");
    info->input_host_bytes = bytes * (cfg->reduction_op == BENCH_REDUCE_DOT ? 2U : 1U);
    info->output_host_bytes = wide ? sizeof(double) : sizeof(float);
    *raw = bench;
    return true;
}

static bool descriptive_float_prepare(const bench_config *cfg, void **raw,
                                      bench_workload_info *info,
                                      char *error, size_t error_size)
{
    bench_config selected = *cfg;
    const char *operation = cfg->operation == NULL ? "mean" : cfg->operation;
    if (strcmp(operation, "mean") == 0) selected.reduction_op = BENCH_REDUCE_MEAN;
    else if (strcmp(operation, "product") == 0) selected.reduction_op = BENCH_REDUCE_PRODUCT;
    else if (strcmp(operation, "sum") == 0) selected.reduction_op = BENCH_REDUCE_SUM;
    else if (strcmp(operation, "min") == 0) selected.reduction_op = BENCH_REDUCE_MIN;
    else if (strcmp(operation, "max") == 0) selected.reduction_op = BENCH_REDUCE_MAX;
    else {
        snprintf(error, error_size, "unsupported descriptive-float operation '%s'", operation);
        return false;
    }
    return reduction_prepare(&selected, raw, info, error, error_size);
}

static void reduction_cleanup_backend(void *raw, bench_backend_id kind, void *pointer)
{
    (void)raw; (void)kind;
    reduction_backend *backend = pointer;
    if (backend == NULL) return;
    if (backend->raw != NULL) {
        raw_vk_pipeline_destroy(backend->raw, backend->raw_pipeline);
        raw_vk_buffer_destroy(backend->raw, backend->raw_a);
        raw_vk_buffer_destroy(backend->raw, backend->raw_b);
        raw_vk_buffer_destroy(backend->raw, backend->raw_out);
        raw_vk_destroy(backend->raw);
    }
    if (backend->compute != NULL) {
        sulfur_bench_pipeline_destroy(&backend->compute_pipeline);
        sulfur_buffer_destroy(backend->compute_a);
        sulfur_buffer_destroy(backend->compute_b);
        sulfur_buffer_destroy(backend->compute_out);
        sulfur_bench_compute_destroy(backend->compute);
    }
    sulfur_math_context_destroy(backend->math);
    bench_pool_destroy(backend->pool);
    free(backend->thread_results);
    free(backend->partials);
    free(backend);
}

static bool reduction_init_backend(void *raw, bench_backend_id kind, void **pointer,
                                   bench_init_info *init, char *reason, size_t reason_size)
{
    const reduction_bench *bench = raw;
    reduction_backend *backend = calloc(1U, sizeof(*backend));
    if (backend == NULL) return false;
    backend->bench = bench;
    if (kind == BENCH_BACKEND_NATIVE_SINGLE || kind == BENCH_BACKEND_NATIVE_MULTI) {
        if (kind == BENCH_BACKEND_NATIVE_MULTI) backend->pool = bench_pool_create(bench->cfg.threads);
        const uint32_t workers = backend->pool != NULL ? bench_pool_size(backend->pool) : 1U;
        backend->thread_results = calloc(workers, sizeof(*backend->thread_results));
        if (backend->thread_results == NULL ||
            (kind == BENCH_BACKEND_NATIVE_MULTI && backend->pool == NULL)) {
            reduction_cleanup_backend(raw, kind, backend);
            snprintf(reason, reason_size, "native worker allocation failed");
            return false;
        }
    } else if (kind == BENCH_BACKEND_RAW_VULKAN || kind == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (bench->count > UINT32_MAX) {
            reduction_cleanup_backend(raw, kind, backend);
            snprintf(reason, reason_size, "element count exceeds shader limit");
            return false;
        }
        backend->partials = malloc((size_t)bench->partial_bytes);
        if (backend->partials == NULL) {
            reduction_cleanup_backend(raw, kind, backend);
            snprintf(reason, reason_size, "partial allocation failed");
            return false;
        }
        const bool dot = bench->cfg.reduction_op == BENCH_REDUCE_DOT;
        const void *spirv = dot
            ? (bench->wide ? (const void *)bench_reduction_reduce_dot_fp64_spirv :
                             (const void *)bench_reduction_reduce_dot_fp32_spirv)
            : (bench->wide ? (const void *)bench_reduction_reduce_op_fp64_spirv :
                             (const void *)bench_reduction_reduce_op_fp32_spirv);
        const size_t spirv_size = dot
            ? (bench->wide ? sizeof(bench_reduction_reduce_dot_fp64_spirv) :
                             sizeof(bench_reduction_reduce_dot_fp32_spirv))
            : (bench->wide ? sizeof(bench_reduction_reduce_op_fp64_spirv) :
                             sizeof(bench_reduction_reduce_op_fp32_spirv));
        if (kind == BENCH_BACKEND_RAW_VULKAN) {
            raw_vk_device_info device;
            if (!raw_vk_create(bench->cfg.gpu_index, bench->wide, &backend->raw,
                               &device, reason, reason_size)) {
                reduction_cleanup_backend(raw, kind, backend);
                return false;
            }
            if (bench->bytes > device.max_storage_range ||
                bench->partial_bytes > device.max_storage_range ||
                !raw_vk_buffer_create(backend->raw, bench->bytes, true, &backend->raw_a) ||
                (dot && !raw_vk_buffer_create(backend->raw, bench->bytes, true,
                                              &backend->raw_b)) ||
                !raw_vk_buffer_create(backend->raw, bench->partial_bytes, true,
                                      &backend->raw_out) ||
                !raw_vk_pipeline_create(backend->raw, spirv, spirv_size,
                                        dot ? 3U : 2U, sizeof(reduction_push),
                                        &backend->raw_pipeline)) {
                reduction_cleanup_backend(raw, kind, backend);
                snprintf(reason, reason_size, "raw Vulkan buffer or pipeline unsupported");
                return false;
            }
        } else {
            sulfur_device_information device;
            if (!sulfur_bench_compute_create(bench->cfg.gpu_index, bench->wide,
                                             &backend->compute, &device,
                                             reason, reason_size)) {
                reduction_cleanup_backend(raw, kind, backend);
                return false;
            }
            const sulfur_compute_binding_description bindings[3] = {
                {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                 .access = SULFUR_COMPUTE_READ},
                {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                 .access = dot ? SULFUR_COMPUTE_READ : SULFUR_COMPUTE_WRITE},
                {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                 .access = SULFUR_COMPUTE_WRITE},
            };
            const uint32_t local[3] = {256U, 1U, 1U};
            if (bench->bytes > device.limits.max_storage_buffer_range ||
                bench->partial_bytes > device.limits.max_storage_buffer_range ||
                !sulfur_bench_buffer_create(backend->compute, bench->bytes,
                                            &backend->compute_a) ||
                (dot && !sulfur_bench_buffer_create(backend->compute, bench->bytes,
                                                    &backend->compute_b)) ||
                !sulfur_bench_buffer_create(backend->compute, bench->partial_bytes,
                                            &backend->compute_out) ||
                !sulfur_bench_pipeline_create(backend->compute, spirv, spirv_size,
                                              bindings, dot ? 3U : 2U,
                                              sizeof(reduction_push), local,
                                              256U * (bench->wide ? sizeof(double) : sizeof(float)),
                                              bench->wide, &backend->compute_pipeline)) {
                reduction_cleanup_backend(raw, kind, backend);
                snprintf(reason, reason_size, "Sulfur Compute buffer or pipeline unsupported");
                return false;
            }
        }
        init->device_bytes = bench->bytes * (dot ? 2U : 1U) + bench->partial_bytes;
        init->host_bytes = bench->partial_bytes;
    } else if (kind == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&backend->math) != SULFUR_STATUS_SUCCESS) {
            reduction_cleanup_backend(raw, kind, backend);
            snprintf(reason, reason_size, "Math context creation failed");
            return false;
        }
    }
    *pointer = backend;
    return true;
}

static bool reduction_run_once(void *raw, bench_backend_id kind, void *pointer,
                               bench_run_timing *timing, char *error, size_t error_size)
{
    const reduction_bench *bench = raw;
    reduction_backend *backend = pointer;
    const bench_reduction_op op = bench->cfg.reduction_op;
    const double started = bench_now_seconds();
    if (kind == BENCH_BACKEND_NATIVE_SINGLE || kind == BENCH_BACKEND_NATIVE_MULTI) {
        if (kind == BENCH_BACKEND_NATIVE_MULTI) {
            bench_pool_parallel_for(backend->pool, bench->count,
                                    reduction_native_slice, backend);
        } else {
            reduction_native_slice(backend, 0U, bench->count, 0U);
        }
        const uint32_t workers = kind == BENCH_BACKEND_NATIVE_MULTI
            ? bench_pool_size(backend->pool) : 1U;
        long double result = op == BENCH_REDUCE_MIN ? INFINITY :
                             op == BENCH_REDUCE_MAX ? -INFINITY :
                             op == BENCH_REDUCE_PRODUCT ? 1.0L : 0.0L;
        for (uint32_t i = 0U; i < workers; ++i) {
            if (op == BENCH_REDUCE_MIN) result = fminl(result, backend->thread_results[i]);
            else if (op == BENCH_REDUCE_MAX) result = fmaxl(result, backend->thread_results[i]);
            else if (op == BENCH_REDUCE_PRODUCT) result *= backend->thread_results[i];
            else result += backend->thread_results[i];
        }
        if (op == BENCH_REDUCE_MEAN) result /= (long double)bench->count;
        backend->result = result;
        timing->total_s = bench_now_seconds() - started;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    if (kind == BENCH_BACKEND_RAW_VULKAN || kind == BENCH_BACKEND_SULFUR_COMPUTE) {
        const bool dot = op == BENCH_REDUCE_DOT;
        const reduction_push push = {(uint32_t)bench->count,
                                     op == BENCH_REDUCE_MIN ? 2U :
                                     op == BENCH_REDUCE_MAX ? 3U :
                                     op == BENCH_REDUCE_PRODUCT ? 1U : 0U,
                                     bench->groups, 0U};
        bool success = false;
        if (kind == BENCH_BACKEND_RAW_VULKAN) {
            raw_vk_buffer *buffers[3] = {backend->raw_a,
                                          dot ? backend->raw_b : backend->raw_out,
                                          backend->raw_out};
            const raw_vk_dispatch_step step = {backend->raw_pipeline, buffers,
                                                dot ? 3U : 2U, &push, sizeof(push),
                                                {bench->groups, 1U, 1U}};
            success = raw_vk_upload(backend->raw, backend->raw_a, bench->a,
                                    bench->bytes, &timing->upload_s) &&
                      (!dot || raw_vk_upload(backend->raw, backend->raw_b, bench->b,
                                             bench->bytes, &timing->upload_s)) &&
                      raw_vk_execute_steps(backend->raw, &step, 1U,
                                           &timing->compute_host_s,
                                           &timing->compute_device_s) &&
                      raw_vk_readback(backend->raw, backend->raw_out,
                                      backend->partials, bench->partial_bytes,
                                      &timing->readback_s);
            timing->has_device_time = raw_vk_info(backend->raw)->supports_timestamps;
        } else {
            sulfur_buffer *buffers[3] = {backend->compute_a,
                                          dot ? backend->compute_b : backend->compute_out,
                                          backend->compute_out};
            const uint64_t sizes[3] = {bench->bytes,
                                       dot ? bench->bytes : bench->partial_bytes,
                                       bench->partial_bytes};
            const sulfur_bench_step step = {&backend->compute_pipeline, buffers, sizes,
                                            dot ? 3U : 2U, &push, sizeof(push),
                                            {bench->groups, 1U, 1U}};
            success = sulfur_bench_upload(backend->compute, backend->compute_a,
                                          bench->a, bench->bytes, &timing->upload_s) &&
                      (!dot || sulfur_bench_upload(backend->compute, backend->compute_b,
                                                   bench->b, bench->bytes,
                                                   &timing->upload_s)) &&
                      sulfur_bench_execute_steps(&step, 1U, &timing->compute_host_s,
                                                 &timing->compute_device_s,
                                                 &timing->has_device_time) &&
                      sulfur_bench_readback(backend->compute, backend->compute_out,
                                            backend->partials, bench->partial_bytes,
                                            &timing->readback_s);
        }
        if (!success) {
            snprintf(error, error_size, "reduction GPU execution failed");
            return false;
        }
        long double result = op == BENCH_REDUCE_MIN ? INFINITY :
                             op == BENCH_REDUCE_MAX ? -INFINITY :
                             op == BENCH_REDUCE_PRODUCT ? 1.0L : 0.0L;
        for (uint32_t i = 0U; i < bench->groups; ++i) {
            const long double value = bench->wide
                ? ((const double *)backend->partials)[i] :
                  ((const float *)backend->partials)[i];
            if (op == BENCH_REDUCE_MIN) result = fminl(result, value);
            else if (op == BENCH_REDUCE_MAX) result = fmaxl(result, value);
            else if (op == BENCH_REDUCE_PRODUCT) result *= value;
            else result += value;
        }
        if (op == BENCH_REDUCE_MEAN) result /= (long double)bench->count;
        backend->result = result;
        timing->total_s = bench_now_seconds() - started;
        return true;
    }
    sulfur_status status;
    if (bench->wide) {
        double result = 0.0;
        if (op == BENCH_REDUCE_SUM) status = sulfur_reduce_sum_f64(backend->math, bench->a, bench->count, &result);
        else if (op == BENCH_REDUCE_MIN) status = sulfur_reduce_min_f64(backend->math, bench->a, bench->count, &result);
        else if (op == BENCH_REDUCE_MAX) status = sulfur_reduce_max_f64(backend->math, bench->a, bench->count, &result);
        else if (op == BENCH_REDUCE_MEAN) status = sulfur_reduce_mean_f64(backend->math, bench->a, bench->count, &result);
        else if (op == BENCH_REDUCE_PRODUCT) status = sulfur_reduce_product_f64(backend->math, bench->a, bench->count, &result);
        else status = sulfur_reduce_dot_f64(backend->math, bench->a, bench->b, bench->count, &result);
        backend->result = result;
    } else {
        float result = 0.0f;
        if (op == BENCH_REDUCE_SUM) status = sulfur_reduce_sum_f32(backend->math, bench->a, bench->count, &result);
        else if (op == BENCH_REDUCE_MIN) status = sulfur_reduce_min_f32(backend->math, bench->a, bench->count, &result);
        else if (op == BENCH_REDUCE_MAX) status = sulfur_reduce_max_f32(backend->math, bench->a, bench->count, &result);
        else if (op == BENCH_REDUCE_MEAN) status = sulfur_reduce_mean_f32(backend->math, bench->a, bench->count, &result);
        else if (op == BENCH_REDUCE_PRODUCT) status = sulfur_reduce_product_f32(backend->math, bench->a, bench->count, &result);
        else status = sulfur_reduce_dot_f32(backend->math, bench->a, bench->b, bench->count, &result);
        backend->result = result;
    }
    timing->total_s = bench_now_seconds() - started;
    timing->compute_host_s = timing->total_s;
    if (status != SULFUR_STATUS_SUCCESS) {
        snprintf(error, error_size, "Sulfur reduction: %s", sulfur_status_string(status));
        return false;
    }
    bench_apply_sulfur_diag(backend->math, timing);
    return true;
}

static void reduction_verify(void *raw, bench_backend_id kind, void *pointer,
                             bench_verify_info *result)
{
    (void)kind;
    const reduction_bench *bench = raw;
    const reduction_backend *backend = pointer;
    const long double error = fabsl(backend->result - bench->reference);
    const long double scale = fmaxl(1.0L, fabsl(bench->reference));
    const long double tolerance = bench->wide ? 1.0e-9L : 1.0e-3L;
    result->passed = error <= tolerance * scale;
    result->max_abs_err = (double)error;
    result->max_rel_err = (double)(error / scale);
    snprintf(result->summary, sizeof(result->summary), "reference=%.8Lg actual=%.8Lg",
             bench->reference, backend->result);
}

static void reduction_destroy(void *raw)
{
    reduction_bench *bench = raw;
    if (bench == NULL) return;
    free(bench->a);
    free(bench->b);
    free(bench);
}

const bench_descriptor *bench_reduction_descriptor(void)
{
    static const bench_descriptor descriptor = {
        .name = "reduction",
        .title = "Array Sum, Minimum, Maximum, and Dot Product",
        .discipline = "Parallel Algorithms",
        .size_summary = "small=1M, medium=16M, large=128M, extreme=512M elements",
        .prepare = reduction_prepare,
        .init_backend = reduction_init_backend,
        .run_once = reduction_run_once,
        .verify = reduction_verify,
        .cleanup_backend = reduction_cleanup_backend,
        .destroy = reduction_destroy,
    };
    return &descriptor;
}

const bench_descriptor *bench_descriptive_float_descriptor(void)
{
    static const bench_descriptor descriptor = {
        .name = "descriptive-float",
        .title = "Floating-Point Descriptive Statistics",
        .discipline = "Statistics",
        .size_summary = "small=1M, medium=16M, large=128M, extreme=512M elements",
        .prepare = descriptive_float_prepare,
        .init_backend = reduction_init_backend,
        .run_once = reduction_run_once,
        .verify = reduction_verify,
        .cleanup_backend = reduction_cleanup_backend,
        .destroy = reduction_destroy,
    };
    return &descriptor;
}
