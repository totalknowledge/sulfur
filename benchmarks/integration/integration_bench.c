#include "benchmarks/benchmark.h"

#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "benchmarks/integration/midpoint_pi_fp32.inc"
#include "benchmarks/integration/midpoint_pi_fp64.inc"

#define BENCH_INT_WORKGROUPS 1024U

typedef struct int_push_f32 {
    uint32_t count, workgroups, pad0, pad1;
    float h, h_chunk, pad2, pad3;
} int_push_f32;

typedef struct int_push_f64 {
    uint32_t count, workgroups, pad0, pad1;
    double h, h_chunk, pad2, pad3;
} int_push_f64;

typedef struct integrate_ctx {
    bench_config cfg;
    uint64_t intervals;
    bool fp64;
    uint32_t workgroups;
    uint64_t partial_bytes;
} integrate_ctx;

typedef struct integrate_be {
    double result;
    void *partials;
    double *thread_sums;
    bench_thread_pool *pool;
    raw_vk_context *vk;
    raw_vk_buffer *vk_out;
    raw_vk_pipeline *vk_pipe;
    sulfur_bench_compute *sc;
    sulfur_buffer *sc_out;
    sulfur_bench_pipeline sc_pipe;
    sulfur_math_context *math_ctx;
} integrate_be;

typedef struct int_mt_arg {
    const integrate_ctx *ctx;
    double *thread_sums;
} int_mt_arg;

static double integrate_slice_sum(const integrate_ctx *ctx, uint64_t begin, uint64_t end)
{
    const double h = 1.0 / (double)ctx->intervals;
    if (ctx->fp64) {
        double sum = 0.0, comp = 0.0;
        for (uint64_t i = begin; i < end; ++i) {
            const double x = ((double)i + 0.5) * h;
            const double val = 4.0 / (1.0 + x * x);
            const double t = sum + val;
            if (fabs(sum) >= fabs(val)) {
                comp += (sum - t) + val;
            } else {
                comp += (val - t) + sum;
            }
            sum = t;
        }
        return sum + comp;
    }
    const float hf = (float)h;
    const float h_chunk = (float)(1024.0 * h);
    float total = 0.0f, total_comp = 0.0f;
    uint64_t i = begin;
    while (i < end) {
        const uint64_t block_end = (i + 1024U < end) ? (i + 1024U) : end;
        float bsum = 0.0f, bcomp = 0.0f;
        for (; i < block_end; ++i) {
            const uint64_t hi = i >> 10U;
            const uint64_t lo = i & 1023U;
            const float x = (float)hi * h_chunk + ((float)lo + 0.5f) * hf;
            const float val = 4.0f / (1.0f + x * x);
            const float t = bsum + val;
            if (fabsf(bsum) >= fabsf(val)) {
                bcomp += (bsum - t) + val;
            } else {
                bcomp += (val - t) + bsum;
            }
            bsum = t;
        }
        const float bval = bsum + bcomp;
        const float tt = total + bval;
        if (fabsf(total) >= fabsf(bval)) {
            total_comp += (total - tt) + bval;
        } else {
            total_comp += (bval - tt) + total;
        }
        total = tt;
    }
    return (double)(total + total_comp);
}

static void integrate_mt_worker(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    const int_mt_arg *arg = raw;
    arg->thread_sums[worker_idx] = integrate_slice_sum(arg->ctx, begin, end);
}

static double reduce_partials(const integrate_ctx *ctx, const void *partials)
{
    double sum = 0.0, comp = 0.0;
    for (uint32_t i = 0U; i < ctx->workgroups; ++i) {
        const double v = ctx->fp64 ? ((const double *)partials)[i]
                                   : (double)((const float *)partials)[i];
        const double t = sum + v;
        if (fabs(sum) >= fabs(v)) comp += (sum - t) + v;
        else comp += (v - t) + sum;
        sum = t;
    }
    return (sum + comp) / (double)ctx->intervals;
}

static bool integration_prepare(const bench_config *cfg, void **bench_ctx,
                                bench_workload_info *info, char *err, size_t err_size)
{
    static const uint64_t presets[4] = {1000000ULL, 16000000ULL, 256000000ULL, 1000000000ULL};
    const uint64_t intervals = cfg->integrate_intervals != 0U ? cfg->integrate_intervals
                                                              : presets[cfg->size];
    if (intervals == 0U) {
        snprintf(err, err_size, "intervals must be > 0");
        return false;
    }
    const bool fp64 = cfg->precision == BENCH_PREC_FP64;
    integrate_ctx *ctx = calloc(1U, sizeof(*ctx));
    if (ctx == NULL) return false;
    ctx->cfg = *cfg;
    ctx->intervals = intervals;
    ctx->fp64 = fp64;
    const uint64_t groups = (intervals - 1U) / 256U + 1U;
    ctx->workgroups = groups > BENCH_INT_WORKGROUPS ? BENCH_INT_WORKGROUPS : (uint32_t)groups;
    ctx->partial_bytes = (uint64_t)ctx->workgroups * (fp64 ? sizeof(double) : sizeof(float));

    snprintf(info->description, sizeof(info->description),
             "Composite midpoint pi over %llu intervals (0-byte sample input)",
             (unsigned long long)intervals);
    snprintf(info->precision_label, sizeof(info->precision_label), "%s", fp64 ? "FP64" : "FP32");
    info->primary_work = (double)intervals * 1.0e-9;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "GEval/s");
    info->secondary_work = (double)intervals * 6.0e-9;
    snprintf(info->secondary_unit, sizeof(info->secondary_unit), "GFLOP/s");
    info->input_host_bytes = 0U;
    info->output_host_bytes = fp64 ? sizeof(double) : sizeof(float);
    *bench_ctx = ctx;
    return true;
}

static void integration_cleanup_backend(void *raw_ctx, bench_backend_id backend, void *raw_be)
{
    (void)raw_ctx; (void)backend;
    integrate_be *be = raw_be;
    if (be == NULL) return;
    free(be->partials);
    free(be->thread_sums);
    bench_pool_destroy(be->pool);
    if (be->vk != NULL) {
        raw_vk_pipeline_destroy(be->vk, be->vk_pipe);
        raw_vk_buffer_destroy(be->vk, be->vk_out);
        raw_vk_destroy(be->vk);
    }
    if (be->sc != NULL) {
        sulfur_bench_pipeline_destroy(&be->sc_pipe);
        sulfur_buffer_destroy(be->sc_out);
        sulfur_bench_compute_destroy(be->sc);
    }
    sulfur_math_context_destroy(be->math_ctx);
    free(be);
}

static bool integration_init_backend(void *raw_ctx, bench_backend_id backend, void **be_ctx,
                                     bench_init_info *init_info, char *skip_reason,
                                     size_t skip_size)
{
    const integrate_ctx *ctx = raw_ctx;
    integrate_be *be = calloc(1U, sizeof(*be));
    if (be == NULL) return false;

    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        be->pool = bench_pool_create(ctx->cfg.threads);
        be->thread_sums = calloc(ctx->cfg.threads, sizeof(double));
        if (be->pool == NULL || be->thread_sums == NULL) {
            integration_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "thread pool setup failed");
            return false;
        }
    } else if (backend == BENCH_BACKEND_RAW_VULKAN) {
        if (ctx->intervals > UINT32_MAX) {
            integration_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "intervals exceed 32-bit shader counter");
            return false;
        }
        be->partials = malloc((size_t)ctx->partial_bytes);
        raw_vk_device_info vinfo;
        if (be->partials == NULL ||
            !raw_vk_create(ctx->cfg.gpu_index, ctx->fp64, &be->vk, &vinfo,
                           skip_reason, skip_size)) {
            integration_cleanup_backend(raw_ctx, backend, be);
            return false;
        }
        const void *spv = ctx->fp64 ? (const void *)bench_midpoint_pi_fp64_spirv
                                    : (const void *)bench_midpoint_pi_fp32_spirv;
        const size_t spv_sz = ctx->fp64 ? sizeof(bench_midpoint_pi_fp64_spirv)
                                        : sizeof(bench_midpoint_pi_fp32_spirv);
        const uint32_t psz = ctx->fp64 ? (uint32_t)sizeof(int_push_f64)
                                       : (uint32_t)sizeof(int_push_f32);
        if (!raw_vk_buffer_create(be->vk, ctx->partial_bytes, true, &be->vk_out) ||
            !raw_vk_pipeline_create(be->vk, spv, spv_sz, 1U, psz, &be->vk_pipe)) {
            integration_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "raw Vulkan setup failed");
            return false;
        }
        init_info->device_bytes = ctx->partial_bytes;
    } else if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (ctx->intervals > UINT32_MAX) {
            integration_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "intervals exceed 32-bit shader counter");
            return false;
        }
        be->partials = malloc((size_t)ctx->partial_bytes);
        sulfur_device_information sinfo;
        if (be->partials == NULL ||
            !sulfur_bench_compute_create(ctx->cfg.gpu_index, ctx->fp64, &be->sc, &sinfo,
                                         skip_reason, skip_size)) {
            integration_cleanup_backend(raw_ctx, backend, be);
            return false;
        }
        const sulfur_compute_binding_description descs[1] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const uint32_t local[3] = {256U, 1U, 1U};
        const uint32_t smem = (uint32_t)(256U * (ctx->fp64 ? sizeof(double) : sizeof(float)));
        const void *spv = ctx->fp64 ? (const void *)bench_midpoint_pi_fp64_spirv
                                    : (const void *)bench_midpoint_pi_fp32_spirv;
        const size_t spv_sz = ctx->fp64 ? sizeof(bench_midpoint_pi_fp64_spirv)
                                        : sizeof(bench_midpoint_pi_fp32_spirv);
        const uint32_t psz = ctx->fp64 ? (uint32_t)sizeof(int_push_f64)
                                       : (uint32_t)sizeof(int_push_f32);
        if (!sulfur_bench_buffer_create(be->sc, ctx->partial_bytes, &be->sc_out) ||
            !sulfur_bench_pipeline_create(be->sc, spv, spv_sz, descs, 1U, psz, local, smem,
                                          ctx->fp64, &be->sc_pipe)) {
            integration_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "Sulfur compute setup failed");
            return false;
        }
        init_info->device_bytes = ctx->partial_bytes;
    } else if (backend == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&be->math_ctx) != SULFUR_STATUS_SUCCESS) {
            integration_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "sulfur_math_context_create failed");
            return false;
        }
    }
    *be_ctx = be;
    return true;
}

static bool integration_run_once(void *raw_ctx, bench_backend_id backend, void *raw_be,
                                 bench_run_timing *timing, char *err, size_t err_size)
{
    const integrate_ctx *ctx = raw_ctx;
    integrate_be *be = raw_be;
    const double t0 = bench_now_seconds();
    const double h = 1.0 / (double)ctx->intervals;

    if (backend == BENCH_BACKEND_NATIVE_SINGLE) {
        be->result = integrate_slice_sum(ctx, 0U, ctx->intervals) * h;
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        const uint32_t nt = bench_pool_size(be->pool);
        for (uint32_t i = 0U; i < nt; ++i) be->thread_sums[i] = 0.0;
        int_mt_arg arg = {ctx, be->thread_sums};
        bench_pool_parallel_for(be->pool, ctx->intervals, integrate_mt_worker, &arg);
        double sum = 0.0, comp = 0.0;
        for (uint32_t i = 0U; i < nt; ++i) {
            const double v = be->thread_sums[i];
            const double t = sum + v;
            if (fabs(sum) >= fabs(v)) comp += (sum - t) + v;
            else comp += (v - t) + sum;
            sum = t;
        }
        be->result = (sum + comp) * h;
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    if (backend == BENCH_BACKEND_RAW_VULKAN) {
        const int_push_f32 pf32 = {(uint32_t)ctx->intervals, ctx->workgroups, 0U, 0U,
                                   (float)h, (float)(1024.0 * h), 0.0f, 0.0f};
        const int_push_f64 pf64 = {(uint32_t)ctx->intervals, ctx->workgroups, 0U, 0U,
                                   h, 1024.0 * h, 0.0, 0.0};
        raw_vk_buffer *bufs[1] = {be->vk_out};
        const raw_vk_dispatch_step step = {
            .pipeline = be->vk_pipe, .buffers = bufs, .buffer_count = 1U,
            .push_constants = ctx->fp64 ? (const void *)&pf64 : (const void *)&pf32,
            .push_constant_size = ctx->fp64 ? (uint32_t)sizeof(pf64) : (uint32_t)sizeof(pf32),
            .workgroups = {ctx->workgroups, 1U, 1U},
        };
        if (!raw_vk_execute_steps(be->vk, &step, 1U, &timing->compute_host_s,
                                  &timing->compute_device_s)) {
            snprintf(err, err_size, "dispatch failed");
            return false;
        }
        timing->has_device_time = raw_vk_info(be->vk)->supports_timestamps;
        if (!raw_vk_readback(be->vk, be->vk_out, be->partials, ctx->partial_bytes,
                             &timing->readback_s)) {
            snprintf(err, err_size, "readback failed");
            return false;
        }
        be->result = reduce_partials(ctx, be->partials);
        timing->total_s = bench_now_seconds() - t0;
        return true;
    }
    if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        const int_push_f32 pf32 = {(uint32_t)ctx->intervals, ctx->workgroups, 0U, 0U,
                                   (float)h, (float)(1024.0 * h), 0.0f, 0.0f};
        const int_push_f64 pf64 = {(uint32_t)ctx->intervals, ctx->workgroups, 0U, 0U,
                                   h, 1024.0 * h, 0.0, 0.0};
        sulfur_buffer *bufs[1] = {be->sc_out};
        const uint64_t sizes[1] = {ctx->partial_bytes};
        const sulfur_bench_step step = {
            .pipe = &be->sc_pipe, .buffers = bufs, .sizes = sizes, .buffer_count = 1U,
            .push_constants = ctx->fp64 ? (const void *)&pf64 : (const void *)&pf32,
            .push_constant_size = ctx->fp64 ? (uint32_t)sizeof(pf64) : (uint32_t)sizeof(pf32),
            .workgroups = {ctx->workgroups, 1U, 1U},
        };
        if (!sulfur_bench_execute_steps(&step, 1U, &timing->compute_host_s,
                                        &timing->compute_device_s, &timing->has_device_time)) {
            snprintf(err, err_size, "dispatch failed");
            return false;
        }
        if (!sulfur_bench_readback(be->sc, be->sc_out, be->partials, ctx->partial_bytes,
                                   &timing->readback_s)) {
            snprintf(err, err_size, "readback failed");
            return false;
        }
        be->result = reduce_partials(ctx, be->partials);
        timing->total_s = bench_now_seconds() - t0;
        return true;
    }
    if (backend == BENCH_BACKEND_SULFUR_MATH) {
        sulfur_status st;
        if (ctx->fp64) {
            st = sulfur_reduce_integrate_midpoint_f64(
                be->math_ctx, SULFUR_MATH_INTEGRAND_PI_RATIONAL, 0.0, 1.0,
                ctx->intervals, &be->result);
        } else {
            float rf = 0.0f;
            st = sulfur_reduce_integrate_midpoint_f32(
                be->math_ctx, SULFUR_MATH_INTEGRAND_PI_RATIONAL, 0.0f, 1.0f,
                ctx->intervals, &rf);
            be->result = (double)rf;
        }
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        if (st != SULFUR_STATUS_SUCCESS) {
            snprintf(err, err_size, "sulfur_reduce_integrate_midpoint: %s",
                     sulfur_status_string(st));
            return false;
        }
        bench_apply_sulfur_diag(be->math_ctx, timing);
        return true;
    }
    return false;
}

static void integration_verify(void *raw_ctx, bench_backend_id backend, void *raw_be,
                               bench_verify_info *out)
{
    (void)backend;
    const integrate_ctx *ctx = raw_ctx;
    const integrate_be *be = raw_be;
    const double err = fabs(be->result - SULFUR_MATH_PI_F64);
    const double tol = ctx->fp64 ? 1.0e-10 : 1.0e-4;
    out->passed = isfinite(be->result) && err <= tol;
    out->max_abs_err = err;
    out->max_rel_err = err / SULFUR_MATH_PI_F64;
    snprintf(out->summary, sizeof(out->summary), "pi=%.12f |err|=%.2e", be->result, err);
}

static void integration_destroy(void *raw_ctx)
{
    free(raw_ctx);
}

const bench_descriptor *bench_integration_descriptor(void)
{
    static const bench_descriptor desc = {
        .name = "integration",
        .title = "Numerical Integration (Midpoint pi = integral 4/(1+x^2))",
        .discipline = "Calculus / Reduction",
        .size_summary = "small=1M, medium=16M, large=256M, extreme=1B intervals",
        .prepare = integration_prepare,
        .init_backend = integration_init_backend,
        .run_once = integration_run_once,
        .verify = integration_verify,
        .cleanup_backend = integration_cleanup_backend,
        .destroy = integration_destroy,
    };
    return &desc;
}
