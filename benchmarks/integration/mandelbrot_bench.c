#include "benchmarks/benchmark.h"
#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "benchmarks/integration/mandelbrot_fp32.inc"
#include "benchmarks/integration/mandelbrot_fp64.inc"

typedef struct mandelbrot_push_f32 {
    uint32_t width, rows, max_iterations, base_row;
    float min_x, step_x, min_y, step_y;
} mandelbrot_push_f32;

typedef struct mandelbrot_push_f64 {
    uint32_t width, rows, max_iterations, base_row;
    double min_x, step_x, min_y, step_y;
} mandelbrot_push_f64;

typedef struct mandelbrot_bench {
    bench_config cfg;
    uint32_t width, height, max_iterations;
    uint64_t count, bytes;
    double min_x, max_x, min_y, max_y;
    bool wide;
} mandelbrot_bench;

typedef struct mandelbrot_backend {
    const mandelbrot_bench *bench;
    uint32_t *output;
    bench_thread_pool *pool;
    raw_vk_context *raw;
    raw_vk_buffer *raw_output;
    raw_vk_pipeline *raw_pipeline;
    sulfur_bench_compute *compute;
    sulfur_buffer *compute_output;
    sulfur_bench_pipeline compute_pipeline;
    sulfur_math_context *math;
    uint32_t groups_x, groups_y;
} mandelbrot_backend;

static uint32_t mandelbrot_reference(const mandelbrot_bench *bench, uint32_t x, uint32_t y)
{
    uint32_t iteration = 0U;
    if (bench->wide) {
        const double step_x = (bench->max_x - bench->min_x) / bench->width;
        const double step_y = (bench->max_y - bench->min_y) / bench->height;
        const double cx = bench->min_x + ((double)x + 0.5) * step_x;
        const double cy = bench->min_y + ((double)y + 0.5) * step_y;
        double zx = 0.0, zy = 0.0;
        while (iteration < bench->max_iterations && zx * zx + zy * zy <= 4.0) {
            const double next_x = zx * zx - zy * zy + cx;
            zy = 2.0 * zx * zy + cy;
            zx = next_x;
            ++iteration;
        }
    } else {
        const float step_x = (float)((bench->max_x - bench->min_x) / bench->width);
        const float step_y = (float)((bench->max_y - bench->min_y) / bench->height);
        const float cx = (float)bench->min_x + ((float)x + 0.5f) * step_x;
        const float cy = (float)bench->min_y + ((float)y + 0.5f) * step_y;
        float zx = 0.0f, zy = 0.0f;
        while (iteration < bench->max_iterations && zx * zx + zy * zy <= 4.0f) {
            const float next_x = zx * zx - zy * zy + cx;
            zy = 2.0f * zx * zy + cy;
            zx = next_x;
            ++iteration;
        }
    }
    return iteration;
}

static void mandelbrot_native_slice(void *raw, uint64_t first, uint64_t end, uint32_t worker)
{
    (void)worker;
    mandelbrot_backend *backend = raw;
    const mandelbrot_bench *bench = backend->bench;
    for (uint64_t row = first; row < end; ++row) {
        for (uint32_t x = 0U; x < bench->width; ++x) {
            backend->output[row * bench->width + x] =
                mandelbrot_reference(bench, x, (uint32_t)row);
        }
    }
}

static bool mandelbrot_prepare(const bench_config *cfg, void **raw, bench_workload_info *info,
                               char *error, size_t error_size)
{
    static const uint32_t dimensions[4] = {512U, 2048U, 4096U, 8192U};
    static const uint32_t iteration_presets[4] = {128U, 256U, 512U, 1024U};
    const uint32_t width = cfg->conv_width != 0U ? cfg->conv_width : dimensions[cfg->size];
    const uint32_t height = cfg->conv_height != 0U ? cfg->conv_height : dimensions[cfg->size];
    uint64_t count = 0U, bytes = 0U;
    if (!bench_mul_u64(width, height, &count) ||
        !bench_mul_u64(count, sizeof(uint32_t), &bytes) || bytes > SIZE_MAX) {
        snprintf(error, error_size, "Mandelbrot output size overflow");
        return false;
    }
    mandelbrot_bench *bench = calloc(1U, sizeof(*bench));
    if (bench == NULL) return false;
    *bench = (mandelbrot_bench){.cfg = *cfg, .width = width, .height = height,
                                .max_iterations = cfg->fractal_iterations != 0U
                                    ? cfg->fractal_iterations : iteration_presets[cfg->size],
                                .count = count, .bytes = bytes,
                                .min_x = cfg->precision == BENCH_PREC_FP64
                                    ? cfg->fractal_min_x : (double)(float)cfg->fractal_min_x,
                                .max_x = cfg->precision == BENCH_PREC_FP64
                                    ? cfg->fractal_max_x : (double)(float)cfg->fractal_max_x,
                                .min_y = cfg->precision == BENCH_PREC_FP64
                                    ? cfg->fractal_min_y : (double)(float)cfg->fractal_min_y,
                                .max_y = cfg->precision == BENCH_PREC_FP64
                                    ? cfg->fractal_max_y : (double)(float)cfg->fractal_max_y,
                                .wide = cfg->precision == BENCH_PREC_FP64};
    snprintf(info->description, sizeof(info->description), "%u x %u grid, %u iterations",
             width, height, bench->max_iterations);
    snprintf(info->precision_label, sizeof(info->precision_label), "%s",
             bench->wide ? "FP64" : "FP32");
    info->primary_work = (double)count / 1.0e6;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "MPoints/s");
    info->output_host_bytes = bytes;
    *raw = bench;
    return true;
}

static void mandelbrot_cleanup_backend(void *raw, bench_backend_id kind, void *pointer)
{
    (void)raw; (void)kind;
    mandelbrot_backend *backend = pointer;
    if (backend == NULL) return;
    if (backend->raw != NULL) {
        raw_vk_pipeline_destroy(backend->raw, backend->raw_pipeline);
        raw_vk_buffer_destroy(backend->raw, backend->raw_output);
        raw_vk_destroy(backend->raw);
    }
    if (backend->compute != NULL) {
        sulfur_bench_pipeline_destroy(&backend->compute_pipeline);
        sulfur_buffer_destroy(backend->compute_output);
        sulfur_bench_compute_destroy(backend->compute);
    }
    sulfur_math_context_destroy(backend->math);
    bench_pool_destroy(backend->pool);
    free(backend->output);
    free(backend);
}

static bool mandelbrot_init_backend(void *raw, bench_backend_id kind, void **pointer,
                                    bench_init_info *init, char *reason, size_t reason_size)
{
    const mandelbrot_bench *bench = raw;
    mandelbrot_backend *backend = calloc(1U, sizeof(*backend));
    if (backend == NULL) return false;
    backend->bench = bench;
    backend->output = malloc((size_t)bench->bytes);
    if (backend->output == NULL) {
        mandelbrot_cleanup_backend(raw, kind, backend);
        snprintf(reason, reason_size, "output allocation failed");
        return false;
    }
    init->host_bytes = bench->bytes;
    if (kind == BENCH_BACKEND_NATIVE_MULTI) {
        backend->pool = bench_pool_create(bench->cfg.threads);
        if (backend->pool == NULL) {
            mandelbrot_cleanup_backend(raw, kind, backend);
            snprintf(reason, reason_size, "thread pool creation failed");
            return false;
        }
    } else if (kind == BENCH_BACKEND_RAW_VULKAN || kind == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (bench->count > UINT32_MAX) {
            mandelbrot_cleanup_backend(raw, kind, backend);
            snprintf(reason, reason_size, "pixel count exceeds shader limit");
            return false;
        }
        const void *spirv = bench->wide ? (const void *)bench_mandelbrot_fp64_spirv :
                                          (const void *)bench_mandelbrot_fp32_spirv;
        const size_t spirv_size = bench->wide ? sizeof(bench_mandelbrot_fp64_spirv) :
                                                sizeof(bench_mandelbrot_fp32_spirv);
        const uint32_t push_size = bench->wide ? sizeof(mandelbrot_push_f64) :
                                                 sizeof(mandelbrot_push_f32);
        if (kind == BENCH_BACKEND_RAW_VULKAN) {
            raw_vk_device_info device;
            if (!raw_vk_create(bench->cfg.gpu_index, bench->wide, &backend->raw,
                               &device, reason, reason_size)) {
                mandelbrot_cleanup_backend(raw, kind, backend);
                return false;
            }
            const uint32_t groups = (uint32_t)((bench->count - 1U) / 256U + 1U);
            backend->groups_x = groups > device.max_workgroups[0]
                ? device.max_workgroups[0] : groups;
            backend->groups_y = backend->groups_x == 0U ? 0U :
                (groups - 1U) / backend->groups_x + 1U;
            if (bench->bytes > device.max_storage_range ||
                backend->groups_y > device.max_workgroups[1] ||
                !raw_vk_buffer_create(backend->raw, bench->bytes, true,
                                      &backend->raw_output) ||
                !raw_vk_pipeline_create(backend->raw, spirv, spirv_size, 1U,
                                        push_size, &backend->raw_pipeline)) {
                mandelbrot_cleanup_backend(raw, kind, backend);
                snprintf(reason, reason_size, "raw Vulkan grid exceeds device limits");
                return false;
            }
        } else {
            sulfur_device_information device;
            if (!sulfur_bench_compute_create(bench->cfg.gpu_index, bench->wide,
                                             &backend->compute, &device,
                                             reason, reason_size)) {
                mandelbrot_cleanup_backend(raw, kind, backend);
                return false;
            }
            const sulfur_compute_binding_description binding = {
                .binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                .access = SULFUR_COMPUTE_WRITE};
            const uint32_t local[3] = {256U, 1U, 1U};
            const uint32_t groups = (uint32_t)((bench->count - 1U) / 256U + 1U);
            backend->groups_x = groups > device.limits.max_workgroup_count[0]
                ? device.limits.max_workgroup_count[0] : groups;
            backend->groups_y = backend->groups_x == 0U ? 0U :
                (groups - 1U) / backend->groups_x + 1U;
            if (bench->bytes > device.limits.max_storage_buffer_range ||
                backend->groups_y > device.limits.max_workgroup_count[1] ||
                !sulfur_bench_buffer_create(backend->compute, bench->bytes,
                                            &backend->compute_output) ||
                !sulfur_bench_pipeline_create(backend->compute, spirv, spirv_size,
                                              &binding, 1U, push_size, local, 0U,
                                              bench->wide, &backend->compute_pipeline)) {
                mandelbrot_cleanup_backend(raw, kind, backend);
                snprintf(reason, reason_size, "Sulfur Compute grid exceeds device limits");
                return false;
            }
        }
        init->device_bytes = bench->bytes;
    } else if (kind == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&backend->math) != SULFUR_STATUS_SUCCESS) {
            mandelbrot_cleanup_backend(raw, kind, backend);
            snprintf(reason, reason_size, "Math context creation failed");
            return false;
        }
    }
    *pointer = backend;
    return true;
}

static bool mandelbrot_run_once(void *raw, bench_backend_id kind, void *pointer,
                                bench_run_timing *timing, char *error, size_t error_size)
{
    const mandelbrot_bench *bench = raw;
    mandelbrot_backend *backend = pointer;
    const double started = bench_now_seconds();
    if (kind == BENCH_BACKEND_NATIVE_SINGLE || kind == BENCH_BACKEND_NATIVE_MULTI) {
        if (kind == BENCH_BACKEND_NATIVE_MULTI) {
            bench_pool_parallel_for(backend->pool, bench->height,
                                    mandelbrot_native_slice, backend);
        } else {
            mandelbrot_native_slice(backend, 0U, bench->height, 0U);
        }
        timing->total_s = bench_now_seconds() - started;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    if (kind == BENCH_BACKEND_RAW_VULKAN || kind == BENCH_BACKEND_SULFUR_COMPUTE) {
        const double step_x = (bench->max_x - bench->min_x) / bench->width;
        const double step_y = (bench->max_y - bench->min_y) / bench->height;
        const mandelbrot_push_f32 push_f32 = {
            bench->width, bench->height, bench->max_iterations, 0U,
            (float)bench->min_x, (float)step_x, (float)bench->min_y, (float)step_y};
        const mandelbrot_push_f64 push_f64 = {
            bench->width, bench->height, bench->max_iterations, 0U,
            bench->min_x, step_x, bench->min_y, step_y};
        const void *push = bench->wide ? (const void *)&push_f64 : (const void *)&push_f32;
        const uint32_t push_size = bench->wide ? sizeof(push_f64) : sizeof(push_f32);
        bool success;
        if (kind == BENCH_BACKEND_RAW_VULKAN) {
            raw_vk_buffer *buffers[1] = {backend->raw_output};
            const raw_vk_dispatch_step step = {backend->raw_pipeline, buffers, 1U,
                                                push, push_size,
                                                {backend->groups_x, backend->groups_y, 1U}};
            success = raw_vk_execute_steps(backend->raw, &step, 1U,
                                           &timing->compute_host_s,
                                           &timing->compute_device_s) &&
                      raw_vk_readback(backend->raw, backend->raw_output,
                                      backend->output, bench->bytes,
                                      &timing->readback_s);
            timing->has_device_time = raw_vk_info(backend->raw)->supports_timestamps;
        } else {
            sulfur_buffer *buffers[1] = {backend->compute_output};
            const uint64_t sizes[1] = {bench->bytes};
            const sulfur_bench_step step = {&backend->compute_pipeline, buffers,
                                            sizes, 1U, push, push_size,
                                            {backend->groups_x, backend->groups_y, 1U}};
            success = sulfur_bench_execute_steps(&step, 1U, &timing->compute_host_s,
                                                 &timing->compute_device_s,
                                                 &timing->has_device_time) &&
                      sulfur_bench_readback(backend->compute, backend->compute_output,
                                            backend->output, bench->bytes,
                                            &timing->readback_s);
        }
        if (!success) {
            snprintf(error, error_size, "Mandelbrot GPU execution failed");
            return false;
        }
        timing->total_s = bench_now_seconds() - started;
        return true;
    }
    const sulfur_status status = bench->wide
        ? sulfur_mandelbrot_f64(backend->math, bench->width, bench->height,
                               bench->min_x, bench->max_x, bench->min_y, bench->max_y,
                               bench->max_iterations, backend->output)
        : sulfur_mandelbrot_f32(backend->math, bench->width, bench->height,
                               (float)bench->min_x, (float)bench->max_x,
                               (float)bench->min_y, (float)bench->max_y,
                               bench->max_iterations, backend->output);
    timing->total_s = bench_now_seconds() - started;
    timing->compute_host_s = timing->total_s;
    if (status != SULFUR_STATUS_SUCCESS) {
        snprintf(error, error_size, "Sulfur Mandelbrot: %s", sulfur_status_string(status));
        return false;
    }
    bench_apply_sulfur_diag(backend->math, timing);
    return true;
}

static void mandelbrot_verify(void *raw, bench_backend_id kind, void *pointer,
                              bench_verify_info *result)
{
    (void)kind;
    const mandelbrot_bench *bench = raw;
    const mandelbrot_backend *backend = pointer;
    const uint64_t checked = bench->count <= 262144U ? bench->count : 4096U;
    uint64_t mismatches = 0U;
    uint64_t iterations = 0U;
    for (uint64_t sample = 0U; sample < checked; ++sample) {
        const uint64_t i = checked == bench->count ? sample :
                           sample * bench->count / checked;
        const uint32_t expected = mandelbrot_reference(bench,
            (uint32_t)(i % bench->width), (uint32_t)(i / bench->width));
        const uint32_t actual = backend->output[i];
        if (actual != expected) ++mismatches;
        iterations += actual;
    }
    result->passed = mismatches == 0U;
    result->max_abs_err = mismatches == 0U ? 0.0 : 1.0;
    snprintf(result->summary, sizeof(result->summary),
             "checked=%llu mismatches=%llu sampled_iterations=%llu",
             (unsigned long long)checked, (unsigned long long)mismatches,
             (unsigned long long)iterations);
}

static void mandelbrot_destroy(void *raw)
{
    free(raw);
}

const bench_descriptor *bench_mandelbrot_descriptor(void)
{
    static const bench_descriptor descriptor = {
        .name = "mandelbrot",
        .title = "Mandelbrot Escape-Time Grid",
        .discipline = "Numerical Mathematics",
        .size_summary = "small=512², medium=2048², large=4096², extreme=8192²",
        .prepare = mandelbrot_prepare,
        .init_backend = mandelbrot_init_backend,
        .run_once = mandelbrot_run_once,
        .verify = mandelbrot_verify,
        .cleanup_backend = mandelbrot_cleanup_backend,
        .destroy = mandelbrot_destroy,
    };
    return &descriptor;
}
