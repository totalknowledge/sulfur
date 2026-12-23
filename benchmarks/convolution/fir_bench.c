#include "benchmarks/benchmark.h"

#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "benchmarks/convolution/fir_fp32.inc"
#include "benchmarks/convolution/fir_fp64.inc"

typedef struct fir_bench_push {
    uint32_t out_len;
    uint32_t in_offset;
    uint32_t in_avail;
    uint32_t taps;
    uint32_t in_stride;
    uint32_t out_stride;
    uint32_t grid_x;
    uint32_t pad;
} fir_bench_push;

typedef struct fir_bench_ctx {
    bench_config cfg;
    uint64_t signal_length;
    uint32_t batch_count;
    uint32_t tap_count;
    uint32_t filter_mode;
    uint64_t total_samples;
    bool fp64;
    uint64_t signal_bytes;
    uint64_t coeff_bytes;
    void *input;
    void *coeffs;
    void *ref_out;
} fir_bench_ctx;

typedef struct fir_bench_be {
    void *out;
    bench_thread_pool *pool;
    raw_vk_context *vk;
    raw_vk_buffer *vk_in;
    raw_vk_buffer *vk_coeffs;
    raw_vk_buffer *vk_out;
    raw_vk_pipeline *vk_pipe;
    sulfur_bench_compute *sc;
    sulfur_buffer *sc_in;
    sulfur_buffer *sc_coeffs;
    sulfur_buffer *sc_out;
    sulfur_bench_pipeline sc_pipe;
    sulfur_math_context *math_ctx;
    uint32_t grid_x;
    uint32_t grid_y;
} fir_bench_be;

typedef struct fir_mt_arg {
    const fir_bench_ctx *ctx;
    void *out;
    uint64_t chunk_len;
    uint64_t chunks_per_batch;
} fir_mt_arg;

static bool fir_bench_grid(uint32_t out_len, uint32_t max_wg_x, uint32_t max_wg_y,
                           uint32_t *grid_x_out, uint32_t *grid_y_out)
{
    if (out_len == 0U || max_wg_x == 0U || max_wg_y == 0U) {
        return false;
    }
    const uint32_t total_wg = (out_len - 1U) / 256U + 1U;
    const uint32_t cap_x = max_wg_x < 65535U ? max_wg_x : 65535U;
    uint32_t gx = total_wg;
    uint32_t gy = 1U;
    if (total_wg > cap_x) {
        gx = cap_x;
        gy = (total_wg - 1U) / cap_x + 1U;
    }
    if (gx > max_wg_x || gy > max_wg_y) {
        return false;
    }
    *grid_x_out = gx;
    *grid_y_out = gy;
    return true;
}

static void fir_bench_eval_range(const fir_bench_ctx *ctx, void *out_base, uint32_t b,
                                 uint64_t n_begin, uint64_t n_end)
{
    const uint64_t len = ctx->signal_length;
    const uint32_t taps = ctx->tap_count;
    const size_t offset = (size_t)((uint64_t)b * len);
    if (ctx->fp64) {
        const double *src = (const double *)ctx->input + offset;
        const double *c = ctx->coeffs;
        double *dst = (double *)out_base + offset;
        const uint64_t boundary = n_end < (uint64_t)taps ? n_end : (uint64_t)taps;
        for (uint64_t n = n_begin; n < boundary; ++n) {
            double acc = 0.0;
            for (uint32_t k = 0U; k <= (uint32_t)n; ++k) {
                acc += src[n - k] * c[k];
            }
            dst[n] = acc;
        }
        const uint64_t steady_start = n_begin > (uint64_t)taps ? n_begin : (uint64_t)taps;
        for (uint64_t n = steady_start; n < n_end; ++n) {
            double acc = 0.0;
            for (uint32_t k = 0U; k < taps; ++k) {
                acc += src[n - k] * c[k];
            }
            dst[n] = acc;
        }
    } else {
        const float *src = (const float *)ctx->input + offset;
        const float *c = ctx->coeffs;
        float *dst = (float *)out_base + offset;
        const uint64_t boundary = n_end < (uint64_t)taps ? n_end : (uint64_t)taps;
        for (uint64_t n = n_begin; n < boundary; ++n) {
            float acc = 0.0f;
            for (uint32_t k = 0U; k <= (uint32_t)n; ++k) {
                acc += src[n - k] * c[k];
            }
            dst[n] = acc;
        }
        const uint64_t steady_start = n_begin > (uint64_t)taps ? n_begin : (uint64_t)taps;
        for (uint64_t n = steady_start; n < n_end; ++n) {
            float acc = 0.0f;
            for (uint32_t k = 0U; k < taps; ++k) {
                acc += src[n - k] * c[k];
            }
            dst[n] = acc;
        }
    }
}

static void fir_mt_slice(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const fir_mt_arg *arg = raw;
    const fir_bench_ctx *ctx = arg->ctx;
    for (uint64_t item = begin; item < end; ++item) {
        const uint32_t b = (uint32_t)(item / arg->chunks_per_batch);
        const uint64_t cidx = item % arg->chunks_per_batch;
        const uint64_t n_begin = cidx * arg->chunk_len;
        uint64_t n_end = n_begin + arg->chunk_len;
        if (n_end > ctx->signal_length) {
            n_end = ctx->signal_length;
        }
        fir_bench_eval_range(ctx, arg->out, b, n_begin, n_end);
    }
}

static const char *fir_filter_name(uint32_t mode)
{
    switch (mode) {
        case 0U: return "lowpass";
        case 1U: return "highpass";
        case 2U: return "arbitrary";
        default: return "unknown";
    }
}

static bool fir_prepare(const bench_config *cfg, void **bench_ctx, bench_workload_info *info,
                        char *err, size_t err_size)
{
    static const uint64_t total_presets[4] = {
        65536ULL, 1048576ULL, 16777216ULL, 134217728ULL,
    };
    const uint32_t taps = cfg->fir_taps != 0U ? cfg->fir_taps : 64U;
    const uint32_t batch = cfg->fir_batch != 0U ? cfg->fir_batch : 1U;
    const uint32_t mode = cfg->fir_filter;
    if (mode > 2U) {
        snprintf(err, err_size, "invalid fir_filter mode %u (expected 0=lowpass, 1=highpass, 2=arbitrary)",
                 mode);
        return false;
    }
    if (mode == 1U && taps < 2U) {
        snprintf(err, err_size, "highpass FIR requires taps >= 2");
        return false;
    }
    uint64_t sig_len = cfg->fir_length;
    if (sig_len == 0U) {
        sig_len = total_presets[cfg->size] / (uint64_t)batch;
        if (sig_len == 0U) {
            sig_len = 1U;
        }
    }
    const bool fp64 = cfg->precision == BENCH_PREC_FP64;
    const uint64_t elem = fp64 ? sizeof(double) : sizeof(float);
    uint64_t total_samples = 0U;
    uint64_t sig_bytes = 0U;
    uint64_t coeff_bytes = 0U;
    if (!bench_mul_u64(sig_len, batch, &total_samples) ||
        !bench_mul_u64(total_samples, elem, &sig_bytes) ||
        !bench_mul_u64(taps, elem, &coeff_bytes) ||
        sig_bytes > SIZE_MAX || coeff_bytes > SIZE_MAX) {
        snprintf(err, err_size, "FIR buffer dimensions overflow");
        return false;
    }

    fir_bench_ctx *ctx = calloc(1U, sizeof(*ctx));
    if (ctx == NULL) {
        snprintf(err, err_size, "allocation failed");
        return false;
    }
    ctx->cfg = *cfg;
    ctx->signal_length = sig_len;
    ctx->batch_count = batch;
    ctx->tap_count = taps;
    ctx->filter_mode = mode;
    ctx->total_samples = total_samples;
    ctx->fp64 = fp64;
    ctx->signal_bytes = sig_bytes;
    ctx->coeff_bytes = coeff_bytes;
    ctx->input = malloc((size_t)sig_bytes);
    ctx->coeffs = malloc((size_t)coeff_bytes);
    if (ctx->input == NULL || ctx->coeffs == NULL) {
        free(ctx->input);
        free(ctx->coeffs);
        free(ctx);
        snprintf(err, err_size, "allocation failed");
        return false;
    }

    sulfur_status kstat = SULFUR_STATUS_SUCCESS;
    if (mode == 0U) {
        kstat = fp64 ? sulfur_fir_lowpass_f64(taps, 0.2, ctx->coeffs)
                     : sulfur_fir_lowpass_f32(taps, 0.2f, ctx->coeffs);
    } else if (mode == 1U) {
        kstat = fp64 ? sulfur_fir_highpass_f64(taps, 0.25, ctx->coeffs)
                     : sulfur_fir_highpass_f32(taps, 0.25f, ctx->coeffs);
    } else {
        uint64_t krng = cfg->seed ^ 0xF14C0EFFULL;
        double *tmp_c = malloc((size_t)taps * sizeof(double));
        if (tmp_c == NULL) {
            free(ctx->input);
            free(ctx->coeffs);
            free(ctx);
            snprintf(err, err_size, "allocation failed");
            return false;
        }
        double norm = 0.0;
        for (uint32_t k = 0U; k < taps; ++k) {
            tmp_c[k] = 2.0 * bench_rand_unit(&krng) - 1.0;
            norm += fabs(tmp_c[k]);
        }
        if (!(norm > 0.0)) {
            norm = 1.0;
        }
        for (uint32_t k = 0U; k < taps; ++k) {
            const double v = tmp_c[k] / norm;
            if (fp64) {
                ((double *)ctx->coeffs)[k] = v;
            } else {
                ((float *)ctx->coeffs)[k] = (float)v;
            }
        }
        free(tmp_c);
    }
    if (kstat != SULFUR_STATUS_SUCCESS) {
        free(ctx->input);
        free(ctx->coeffs);
        free(ctx);
        snprintf(err, err_size, "FIR kernel generation failed: %s", sulfur_status_string(kstat));
        return false;
    }

    uint64_t rng = cfg->seed ^ 0xF14516A1ULL;
    for (uint64_t i = 0U; i < total_samples; ++i) {
        const double v = 2.0 * bench_rand_unit(&rng) - 1.0;
        if (fp64) {
            ((double *)ctx->input)[i] = v;
        } else {
            ((float *)ctx->input)[i] = (float)v;
        }
    }

    if (total_samples <= 4194304ULL) {
        ctx->ref_out = malloc((size_t)sig_bytes);
        if (ctx->ref_out != NULL) {
            bench_thread_pool *pool = bench_pool_create(cfg->threads);
            const uint64_t chunk_len = 4096ULL;
            const uint64_t chunks_per_batch = (sig_len - 1ULL) / chunk_len + 1ULL;
            fir_mt_arg arg = {ctx, ctx->ref_out, chunk_len, chunks_per_batch};
            if (pool != NULL) {
                bench_pool_parallel_for(pool, (uint64_t)batch * chunks_per_batch,
                                        fir_mt_slice, &arg);
                bench_pool_destroy(pool);
            } else {
                for (uint32_t b = 0U; b < batch; ++b) {
                    fir_bench_eval_range(ctx, ctx->ref_out, b, 0U, sig_len);
                }
            }
        }
    }

    snprintf(info->description, sizeof(info->description),
             "1D FIR (batch=%u, len=%llu, taps=%u, filter=%s)",
             batch, (unsigned long long)sig_len, taps, fir_filter_name(mode));
    snprintf(info->precision_label, sizeof(info->precision_label), "%s", fp64 ? "FP64" : "FP32");
    info->primary_work = 2.0 * (double)total_samples * (double)taps * 1.0e-9;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "GFLOP/s");
    info->secondary_work = (double)total_samples * 1.0e-6;
    snprintf(info->secondary_unit, sizeof(info->secondary_unit), "MSamp/s");
    info->input_host_bytes = sig_bytes + coeff_bytes;
    info->output_host_bytes = sig_bytes;
    *bench_ctx = ctx;
    return true;
}

static void fir_cleanup_backend(void *raw_ctx, bench_backend_id backend, void *raw_be)
{
    (void)raw_ctx;
    (void)backend;
    fir_bench_be *be = raw_be;
    if (be == NULL) {
        return;
    }
    free(be->out);
    bench_pool_destroy(be->pool);
    if (be->vk != NULL) {
        raw_vk_pipeline_destroy(be->vk, be->vk_pipe);
        raw_vk_buffer_destroy(be->vk, be->vk_in);
        raw_vk_buffer_destroy(be->vk, be->vk_coeffs);
        raw_vk_buffer_destroy(be->vk, be->vk_out);
        raw_vk_destroy(be->vk);
    }
    if (be->sc != NULL) {
        sulfur_bench_pipeline_destroy(&be->sc_pipe);
        sulfur_buffer_destroy(be->sc_in);
        sulfur_buffer_destroy(be->sc_coeffs);
        sulfur_buffer_destroy(be->sc_out);
        sulfur_bench_compute_destroy(be->sc);
    }
    sulfur_math_context_destroy(be->math_ctx);
    free(be);
}

static bool fir_init_backend(void *raw_ctx, bench_backend_id backend, void **be_ctx,
                             bench_init_info *init_info, char *skip_reason, size_t skip_size)
{
    const fir_bench_ctx *ctx = raw_ctx;
    fir_bench_be *be = calloc(1U, sizeof(*be));
    if (be == NULL) {
        snprintf(skip_reason, skip_size, "allocation failed");
        return false;
    }
    be->out = malloc((size_t)ctx->signal_bytes);
    if (be->out == NULL) {
        free(be);
        snprintf(skip_reason, skip_size, "allocation failed");
        return false;
    }
    init_info->host_bytes = ctx->signal_bytes;

    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        be->pool = bench_pool_create(ctx->cfg.threads);
        if (be->pool == NULL) {
            fir_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "thread pool failed");
            return false;
        }
    } else if (backend == BENCH_BACKEND_RAW_VULKAN) {
        raw_vk_device_info vinfo;
        if (!raw_vk_create(ctx->cfg.gpu_index, ctx->fp64, &be->vk, &vinfo,
                           skip_reason, skip_size)) {
            fir_cleanup_backend(raw_ctx, backend, be);
            return false;
        }
        if (ctx->signal_length > UINT32_MAX || ctx->total_samples > UINT32_MAX ||
            ctx->signal_bytes > vinfo.max_storage_range ||
            ctx->coeff_bytes > vinfo.max_storage_range ||
            ctx->batch_count > vinfo.max_workgroups[2] ||
            !fir_bench_grid((uint32_t)ctx->signal_length, vinfo.max_workgroups[0],
                            vinfo.max_workgroups[1], &be->grid_x, &be->grid_y)) {
            fir_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "FIR workload exceeds raw Vulkan device limits");
            return false;
        }
        const void *spv = ctx->fp64 ? (const void *)bench_fir_fp64_spirv
                                    : (const void *)bench_fir_fp32_spirv;
        const size_t spv_sz = ctx->fp64 ? sizeof(bench_fir_fp64_spirv)
                                        : sizeof(bench_fir_fp32_spirv);
        if (!raw_vk_buffer_create(be->vk, ctx->signal_bytes, true, &be->vk_in) ||
            !raw_vk_buffer_create(be->vk, ctx->coeff_bytes, true, &be->vk_coeffs) ||
            !raw_vk_buffer_create(be->vk, ctx->signal_bytes, true, &be->vk_out) ||
            !raw_vk_pipeline_create(be->vk, spv, spv_sz, 3U, sizeof(fir_bench_push),
                                    &be->vk_pipe)) {
            fir_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "raw Vulkan setup failed");
            return false;
        }
        init_info->device_bytes = ctx->signal_bytes * 2U + ctx->coeff_bytes;
    } else if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        sulfur_device_information sinfo;
        if (!sulfur_bench_compute_create(ctx->cfg.gpu_index, ctx->fp64, &be->sc, &sinfo,
                                         skip_reason, skip_size)) {
            fir_cleanup_backend(raw_ctx, backend, be);
            return false;
        }
        if (ctx->signal_length > UINT32_MAX || ctx->total_samples > UINT32_MAX ||
            ctx->signal_bytes > sinfo.limits.max_storage_buffer_range ||
            ctx->coeff_bytes > sinfo.limits.max_storage_buffer_range ||
            ctx->batch_count > sinfo.limits.max_workgroup_count[2] ||
            !fir_bench_grid((uint32_t)ctx->signal_length, sinfo.limits.max_workgroup_count[0],
                            sinfo.limits.max_workgroup_count[1], &be->grid_x, &be->grid_y)) {
            fir_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "FIR workload exceeds Sulfur compute device limits");
            return false;
        }
        const sulfur_compute_binding_description descs[3] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const uint32_t local[3] = {256U, 1U, 1U};
        const uint32_t elem = ctx->fp64 ? (uint32_t)sizeof(double) : (uint32_t)sizeof(float);
        const void *spv = ctx->fp64 ? (const void *)bench_fir_fp64_spirv
                                    : (const void *)bench_fir_fp32_spirv;
        const size_t spv_sz = ctx->fp64 ? sizeof(bench_fir_fp64_spirv)
                                        : sizeof(bench_fir_fp32_spirv);
        if (!sulfur_bench_buffer_create(be->sc, ctx->signal_bytes, &be->sc_in) ||
            !sulfur_bench_buffer_create(be->sc, ctx->coeff_bytes, &be->sc_coeffs) ||
            !sulfur_bench_buffer_create(be->sc, ctx->signal_bytes, &be->sc_out) ||
            !sulfur_bench_pipeline_create(be->sc, spv, spv_sz, descs, 3U, sizeof(fir_bench_push),
                                          local, (768U + 512U) * elem, ctx->fp64, &be->sc_pipe)) {
            fir_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "Sulfur compute setup failed");
            return false;
        }
        init_info->device_bytes = ctx->signal_bytes * 2U + ctx->coeff_bytes;
    } else if (backend == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&be->math_ctx) != SULFUR_STATUS_SUCCESS) {
            fir_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "sulfur_math_context_create failed");
            return false;
        }
    }
    *be_ctx = be;
    return true;
}

static bool fir_run_once(void *raw_ctx, bench_backend_id backend, void *raw_be,
                         bench_run_timing *timing, char *err, size_t err_size)
{
    const fir_bench_ctx *ctx = raw_ctx;
    fir_bench_be *be = raw_be;
    const double t0 = bench_now_seconds();

    if (backend == BENCH_BACKEND_NATIVE_SINGLE) {
        for (uint32_t b = 0U; b < ctx->batch_count; ++b) {
            fir_bench_eval_range(ctx, be->out, b, 0U, ctx->signal_length);
        }
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        const uint64_t chunk_len = 4096ULL;
        const uint64_t chunks_per_batch = (ctx->signal_length - 1ULL) / chunk_len + 1ULL;
        fir_mt_arg arg = {ctx, be->out, chunk_len, chunks_per_batch};
        bench_pool_parallel_for(be->pool, (uint64_t)ctx->batch_count * chunks_per_batch,
                                fir_mt_slice, &arg);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    if (backend == BENCH_BACKEND_RAW_VULKAN) {
        if (!raw_vk_upload(be->vk, be->vk_in, ctx->input, ctx->signal_bytes, &timing->upload_s) ||
            !raw_vk_upload(be->vk, be->vk_coeffs, ctx->coeffs, ctx->coeff_bytes,
                           &timing->upload_s)) {
            snprintf(err, err_size, "upload failed");
            return false;
        }
        const fir_bench_push push = {
            .out_len = (uint32_t)ctx->signal_length,
            .in_offset = 0U,
            .in_avail = (uint32_t)ctx->signal_length,
            .taps = ctx->tap_count,
            .in_stride = (uint32_t)ctx->signal_length,
            .out_stride = (uint32_t)ctx->signal_length,
            .grid_x = be->grid_x,
            .pad = 0U,
        };
        raw_vk_buffer *bufs[3] = {be->vk_in, be->vk_coeffs, be->vk_out};
        const raw_vk_dispatch_step step = {
            .pipeline = be->vk_pipe,
            .buffers = bufs,
            .buffer_count = 3U,
            .push_constants = &push,
            .push_constant_size = sizeof(push),
            .workgroups = {be->grid_x, be->grid_y, ctx->batch_count},
        };
        if (!raw_vk_execute_steps(be->vk, &step, 1U, &timing->compute_host_s,
                                  &timing->compute_device_s)) {
            snprintf(err, err_size, "dispatch failed");
            return false;
        }
        timing->has_device_time = raw_vk_info(be->vk)->supports_timestamps;
        if (!raw_vk_readback(be->vk, be->vk_out, be->out, ctx->signal_bytes, &timing->readback_s)) {
            snprintf(err, err_size, "readback failed");
            return false;
        }
        timing->total_s = bench_now_seconds() - t0;
        return true;
    }
    if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (!sulfur_bench_upload(be->sc, be->sc_in, ctx->input, ctx->signal_bytes,
                                 &timing->upload_s) ||
            !sulfur_bench_upload(be->sc, be->sc_coeffs, ctx->coeffs, ctx->coeff_bytes,
                                 &timing->upload_s)) {
            snprintf(err, err_size, "upload failed");
            return false;
        }
        const fir_bench_push push = {
            .out_len = (uint32_t)ctx->signal_length,
            .in_offset = 0U,
            .in_avail = (uint32_t)ctx->signal_length,
            .taps = ctx->tap_count,
            .in_stride = (uint32_t)ctx->signal_length,
            .out_stride = (uint32_t)ctx->signal_length,
            .grid_x = be->grid_x,
            .pad = 0U,
        };
        sulfur_buffer *bufs[3] = {be->sc_in, be->sc_coeffs, be->sc_out};
        const uint64_t sizes[3] = {ctx->signal_bytes, ctx->coeff_bytes, ctx->signal_bytes};
        const sulfur_bench_step step = {
            .pipe = &be->sc_pipe,
            .buffers = bufs,
            .sizes = sizes,
            .buffer_count = 3U,
            .push_constants = &push,
            .push_constant_size = sizeof(push),
            .workgroups = {be->grid_x, be->grid_y, ctx->batch_count},
        };
        if (!sulfur_bench_execute_steps(&step, 1U, &timing->compute_host_s,
                                        &timing->compute_device_s, &timing->has_device_time)) {
            snprintf(err, err_size, "dispatch failed");
            return false;
        }
        if (!sulfur_bench_readback(be->sc, be->sc_out, be->out, ctx->signal_bytes,
                                   &timing->readback_s)) {
            snprintf(err, err_size, "readback failed");
            return false;
        }
        timing->total_s = bench_now_seconds() - t0;
        return true;
    }
    if (backend == BENCH_BACKEND_SULFUR_MATH) {
        const sulfur_status st = ctx->fp64
            ? sulfur_fir_filter_f64(be->math_ctx, ctx->input, be->out, ctx->signal_length,
                                    ctx->batch_count, ctx->coeffs, ctx->tap_count)
            : sulfur_fir_filter_f32(be->math_ctx, ctx->input, be->out, ctx->signal_length,
                                    ctx->batch_count, ctx->coeffs, ctx->tap_count);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        if (st != SULFUR_STATUS_SUCCESS) {
            snprintf(err, err_size, "sulfur_fir_filter: %s", sulfur_status_string(st));
            return false;
        }
        bench_apply_sulfur_diag(be->math_ctx, timing);
        return true;
    }
    return false;
}

static void fir_verify(void *raw_ctx, bench_backend_id backend, void *raw_be,
                       bench_verify_info *out)
{
    (void)backend;
    const fir_bench_ctx *ctx = raw_ctx;
    const fir_bench_be *be = raw_be;
    const double tol = ctx->fp64 ? 1.0e-11 : 1.0e-4;
    double max_abs = 0.0;
    double max_rel = 0.0;
    bool ok = true;

    for (uint64_t i = 0U; i < ctx->total_samples; ++i) {
        const double g = ctx->fp64 ? ((const double *)be->out)[i]
                                   : (double)((const float *)be->out)[i];
        if (!isfinite(g)) {
            ok = false;
            break;
        }
        if (ctx->ref_out != NULL) {
            const double r = ctx->fp64 ? ((const double *)ctx->ref_out)[i]
                                       : (double)((const float *)ctx->ref_out)[i];
            const double e = fabs(g - r);
            const double rel = e / (fabs(r) + 1.0);
            if (e > max_abs) {
                max_abs = e;
            }
            if (rel > max_rel) {
                max_rel = rel;
            }
            if (e > tol * (1.0 + fabs(r))) {
                ok = false;
            }
        }
    }

    if (ctx->ref_out == NULL && ok) {
        uint64_t rng = ctx->cfg.seed ^ 0xF14C4EC5ULL;
        const uint32_t spot_count = 512U;
        for (uint32_t s = 0U; s < spot_count; ++s) {
            uint32_t b = 0U;
            uint64_t n = 0U;
            if (s < 32U) {
                b = s % ctx->batch_count;
                n = s < ctx->signal_length ? s : ctx->signal_length - 1U;
            } else if (s < 40U) {
                b = ctx->batch_count - 1U;
                const uint64_t off = (uint64_t)(s - 32U);
                n = ctx->signal_length > off ? ctx->signal_length - 1U - off : 0U;
            } else {
                b = (uint32_t)(bench_splitmix64(&rng) % ctx->batch_count);
                n = bench_splitmix64(&rng) % ctx->signal_length;
            }
            const size_t base = (size_t)((uint64_t)b * ctx->signal_length);
            const uint32_t max_k = n < (uint64_t)(ctx->tap_count - 1U)
                ? (uint32_t)n : (ctx->tap_count - 1U);
            double expected = 0.0;
            for (uint32_t k = 0U; k <= max_k; ++k) {
                const double xv = ctx->fp64
                    ? ((const double *)ctx->input)[base + (size_t)(n - k)]
                    : (double)((const float *)ctx->input)[base + (size_t)(n - k)];
                const double cv = ctx->fp64
                    ? ((const double *)ctx->coeffs)[k]
                    : (double)((const float *)ctx->coeffs)[k];
                expected += xv * cv;
            }
            const double got = ctx->fp64
                ? ((const double *)be->out)[base + (size_t)n]
                : (double)((const float *)be->out)[base + (size_t)n];
            const double e = fabs(got - expected);
            const double rel = e / (fabs(expected) + 1.0);
            if (e > max_abs) {
                max_abs = e;
            }
            if (rel > max_rel) {
                max_rel = rel;
            }
            if (e > tol * (1.0 + fabs(expected))) {
                ok = false;
            }
        }
    }

    out->passed = ok;
    out->max_abs_err = max_abs;
    out->max_rel_err = max_rel;
    snprintf(out->summary, sizeof(out->summary), "max_abs=%.2e", max_abs);
}

static void fir_destroy(void *raw_ctx)
{
    fir_bench_ctx *ctx = raw_ctx;
    if (ctx == NULL) {
        return;
    }
    free(ctx->input);
    free(ctx->coeffs);
    free(ctx->ref_out);
    free(ctx);
}

const bench_descriptor *bench_fir_descriptor(void)
{
    static const bench_descriptor desc = {
        .name = "fir",
        .title = "Batched 1D FIR Filter",
        .discipline = "Signal / Image Processing",
        .size_summary = "small=65536, medium=1M, large=16M, extreme=128M (taps=64, batch=1)",
        .prepare = fir_prepare,
        .init_backend = fir_init_backend,
        .run_once = fir_run_once,
        .verify = fir_verify,
        .cleanup_backend = fir_cleanup_backend,
        .destroy = fir_destroy,
    };
    return &desc;
}
