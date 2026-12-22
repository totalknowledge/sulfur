#include "benchmarks/benchmark.h"
#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"
#include <sulfur/math/fft.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "benchmarks/integration/fft_fp32.inc"
#include "benchmarks/integration/fft_fp64.inc"

typedef struct fft_bench_push_f32 {
    uint32_t half_length;
    uint32_t log2_half;
    uint32_t log2_length;
    uint32_t stage;
    uint32_t total_butterflies;
    uint32_t inverse;
    float scale;
    float pad;
} fft_bench_push_f32;

typedef struct fft_bench_push_f64 {
    uint32_t half_length;
    uint32_t log2_half;
    uint32_t log2_length;
    uint32_t stage;
    uint32_t total_butterflies;
    uint32_t inverse;
    double scale;
    double pad;
} fft_bench_push_f64;

typedef struct fft_bench_ctx {
    bench_config cfg;
    uint64_t length;
    uint32_t log2_n;
    uint64_t batch;
    uint64_t total_elements;
    uint64_t total_bytes;
    bool fp64;
    void *input;
    void *ref_out;
    double input_energy;
} fft_bench_ctx;

typedef struct fft_bench_be {
    const fft_bench_ctx *ctx;
    void *output;
    void *tmp;
    bench_thread_pool *pool;
    raw_vk_context *vk;
    raw_vk_buffer *vk_a;
    raw_vk_buffer *vk_b;
    raw_vk_pipeline *vk_pipe;
    sulfur_bench_compute *sc;
    sulfur_buffer *sc_a;
    sulfur_buffer *sc_b;
    sulfur_bench_pipeline sc_pipe;
    sulfur_math_context *math;
    uint32_t wg_x;
    uint32_t wg_y;
} fft_bench_be;

static uint32_t fft_bench_log2(uint64_t n)
{
    uint32_t bits = 0U;
    while (n > 1U) {
        n >>= 1U;
        ++bits;
    }
    return bits;
}

static void fft_bench_cpu_one_f64(const sulfur_complexd *in, sulfur_complexd *out,
                                  uint64_t n, uint32_t log2_n)
{
    uint64_t j = 0U;
    for (uint64_t i = 0U; i < n; ++i) {
        out[j] = in[i];
        uint64_t bit = n >> 1U;
        while (bit > 0U && (j & bit) != 0U) {
            j ^= bit;
            bit >>= 1U;
        }
        j |= bit;
    }
    for (uint32_t s = 0U; s < log2_n; ++s) {
        const uint64_t m = 1ULL << s;
        const uint64_t step = m << 1U;
        const double angle_step = -SULFUR_MATH_PI_F64 / (double)m;
        const double w_step_re = cos(angle_step);
        const double w_step_im = sin(angle_step);
        for (uint64_t base = 0U; base < n; base += step) {
            double w_re = 1.0;
            double w_im = 0.0;
            for (uint64_t k = 0U; k < m; ++k) {
                if ((k & 63U) == 0U && k != 0U) {
                    const double theta = angle_step * (double)k;
                    w_re = cos(theta);
                    w_im = sin(theta);
                }
                const sulfur_complexd u = out[base + k];
                const sulfur_complexd v = out[base + k + m];
                const double t_re = w_re * v.re - w_im * v.im;
                const double t_im = w_re * v.im + w_im * v.re;
                out[base + k] = (sulfur_complexd){u.re + t_re, u.im + t_im};
                out[base + k + m] = (sulfur_complexd){u.re - t_re, u.im - t_im};
                const double next_re = w_re * w_step_re - w_im * w_step_im;
                const double next_im = w_re * w_step_im + w_im * w_step_re;
                w_re = next_re;
                w_im = next_im;
            }
        }
    }
}

static void fft_bench_cpu_one_f32(const sulfur_complexf *in, sulfur_complexf *out,
                                  uint64_t n, uint32_t log2_n)
{
    uint64_t j = 0U;
    for (uint64_t i = 0U; i < n; ++i) {
        out[j] = in[i];
        uint64_t bit = n >> 1U;
        while (bit > 0U && (j & bit) != 0U) {
            j ^= bit;
            bit >>= 1U;
        }
        j |= bit;
    }
    for (uint32_t s = 0U; s < log2_n; ++s) {
        const uint64_t m = 1ULL << s;
        const uint64_t step = m << 1U;
        const double angle_step = -SULFUR_MATH_PI_F64 / (double)m;
        const double w_step_re = cos(angle_step);
        const double w_step_im = sin(angle_step);
        for (uint64_t base = 0U; base < n; base += step) {
            double w_re = 1.0;
            double w_im = 0.0;
            for (uint64_t k = 0U; k < m; ++k) {
                if ((k & 63U) == 0U && k != 0U) {
                    const double theta = angle_step * (double)k;
                    w_re = cos(theta);
                    w_im = sin(theta);
                }
                const float wr = (float)w_re;
                const float wi = (float)w_im;
                const sulfur_complexf u = out[base + k];
                const sulfur_complexf v = out[base + k + m];
                const float t_re = wr * v.re - wi * v.im;
                const float t_im = wr * v.im + wi * v.re;
                out[base + k] = (sulfur_complexf){u.re + t_re, u.im + t_im};
                out[base + k + m] = (sulfur_complexf){u.re - t_re, u.im - t_im};
                const double next_re = w_re * w_step_re - w_im * w_step_im;
                const double next_im = w_re * w_step_im + w_im * w_step_re;
                w_re = next_re;
                w_im = next_im;
            }
        }
    }
}

static void fft_mt_batch_worker(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    fft_bench_be *be = raw;
    const fft_bench_ctx *ctx = be->ctx;
    if (ctx->fp64) {
        const sulfur_complexd *in = ctx->input;
        sulfur_complexd *out = be->output;
        for (uint64_t b = begin; b < end; ++b) {
            fft_bench_cpu_one_f64(in + b * ctx->length, out + b * ctx->length,
                                  ctx->length, ctx->log2_n);
        }
    } else {
        const sulfur_complexf *in = ctx->input;
        sulfur_complexf *out = be->output;
        for (uint64_t b = begin; b < end; ++b) {
            fft_bench_cpu_one_f32(in + b * ctx->length, out + b * ctx->length,
                                  ctx->length, ctx->log2_n);
        }
    }
}

typedef struct fft_stockham_arg {
    const void *src;
    void *dst;
    uint64_t half_length;
    uint64_t m;
    double angle_step;
    double w_step_re;
    double w_step_im;
    bool fp64;
} fft_stockham_arg;

static void fft_mt_stockham_worker(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const fft_stockham_arg *arg = raw;
    const uint64_t half = arg->half_length;
    const uint64_t m = arg->m;
    const uint64_t mask = m - 1U;

    uint64_t b = begin;
    while (b < end) {
        const uint64_t k_start = b & mask;
        const uint64_t block_rem = m - k_start;
        const uint64_t run = (end - b) < block_rem ? (end - b) : block_rem;
        double w_re = 1.0;
        double w_im = 0.0;
        if (k_start != 0U) {
            const double theta = arg->angle_step * (double)k_start;
            w_re = cos(theta);
            w_im = sin(theta);
        }
        if (arg->fp64) {
            const sulfur_complexd *src = arg->src;
            sulfur_complexd *dst = arg->dst;
            for (uint64_t step = 0U; step < run; ++step) {
                const uint64_t cur = b + step;
                const uint64_t k = k_start + step;
                if (step != 0U && (k & 63U) == 0U) {
                    const double theta = arg->angle_step * (double)k;
                    w_re = cos(theta);
                    w_im = sin(theta);
                }
                const sulfur_complexd u = src[cur];
                const sulfur_complexd v = src[cur + half];
                const double t_re = w_re * v.re - w_im * v.im;
                const double t_im = w_re * v.im + w_im * v.re;
                const uint64_t out0 = ((cur - k) << 1U) + k;
                dst[out0] = (sulfur_complexd){u.re + t_re, u.im + t_im};
                dst[out0 + m] = (sulfur_complexd){u.re - t_re, u.im - t_im};
                const double next_re = w_re * arg->w_step_re - w_im * arg->w_step_im;
                const double next_im = w_re * arg->w_step_im + w_im * arg->w_step_re;
                w_re = next_re;
                w_im = next_im;
            }
        } else {
            const sulfur_complexf *src = arg->src;
            sulfur_complexf *dst = arg->dst;
            for (uint64_t step = 0U; step < run; ++step) {
                const uint64_t cur = b + step;
                const uint64_t k = k_start + step;
                if (step != 0U && (k & 63U) == 0U) {
                    const double theta = arg->angle_step * (double)k;
                    w_re = cos(theta);
                    w_im = sin(theta);
                }
                const float wr = (float)w_re;
                const float wi = (float)w_im;
                const sulfur_complexf u = src[cur];
                const sulfur_complexf v = src[cur + half];
                const float t_re = wr * v.re - wi * v.im;
                const float t_im = wr * v.im + wi * v.re;
                const uint64_t out0 = ((cur - k) << 1U) + k;
                dst[out0] = (sulfur_complexf){u.re + t_re, u.im + t_im};
                dst[out0 + m] = (sulfur_complexf){u.re - t_re, u.im - t_im};
                const double next_re = w_re * arg->w_step_re - w_im * arg->w_step_im;
                const double next_im = w_re * arg->w_step_im + w_im * arg->w_step_re;
                w_re = next_re;
                w_im = next_im;
            }
        }
        b += run;
    }
}

static bool fft_prepare(const bench_config *cfg, void **bench_ctx, bench_workload_info *info,
                        char *err, size_t err_size)
{
    static const uint64_t length_presets[4] = {4096ULL, 65536ULL, 1048576ULL, 16777216ULL};
    const uint64_t length = cfg->fft_length != 0U ? cfg->fft_length : length_presets[cfg->size];
    const uint64_t batch = cfg->fft_batch != 0U ? cfg->fft_batch : 1U;
    if (length == 0U || (length & (length - 1U)) != 0U) {
        snprintf(err, err_size, "FFT length %llu must be a power of two",
                 (unsigned long long)length);
        return false;
    }

    const bool fp64 = cfg->precision == BENCH_PREC_FP64;
    const uint64_t elem_bytes = fp64 ? sizeof(sulfur_complexd) : sizeof(sulfur_complexf);
    uint64_t total_elements = 0U;
    uint64_t total_bytes = 0U;
    if (!bench_mul_u64(length, batch, &total_elements) ||
        !bench_mul_u64(total_elements, elem_bytes, &total_bytes) ||
        total_bytes > SIZE_MAX) {
        snprintf(err, err_size, "FFT buffer size overflow");
        return false;
    }

    fft_bench_ctx *ctx = calloc(1U, sizeof(*ctx));
    if (ctx == NULL) {
        snprintf(err, err_size, "host allocation failed");
        return false;
    }
    ctx->cfg = *cfg;
    ctx->length = length;
    ctx->log2_n = fft_bench_log2(length);
    ctx->batch = batch;
    ctx->total_elements = total_elements;
    ctx->total_bytes = total_bytes;
    ctx->fp64 = fp64;
    ctx->input = malloc((size_t)total_bytes);
    if (ctx->input == NULL) {
        free(ctx);
        snprintf(err, err_size, "FFT input allocation failed");
        return false;
    }

    uint64_t rng = cfg->seed ^ 0x46465453454544ULL;
    double energy = 0.0;
    if (fp64) {
        sulfur_complexd *in = ctx->input;
        for (uint64_t i = 0U; i < total_elements; ++i) {
            const double re = 2.0 * bench_rand_unit(&rng) - 1.0;
            const double im = 2.0 * bench_rand_unit(&rng) - 1.0;
            in[i] = (sulfur_complexd){re, im};
            energy += re * re + im * im;
        }
    } else {
        sulfur_complexf *in = ctx->input;
        for (uint64_t i = 0U; i < total_elements; ++i) {
            const float re = (float)(2.0 * bench_rand_unit(&rng) - 1.0);
            const float im = (float)(2.0 * bench_rand_unit(&rng) - 1.0);
            in[i] = (sulfur_complexf){re, im};
            energy += (double)re * (double)re + (double)im * (double)im;
        }
    }
    ctx->input_energy = energy;

    snprintf(info->description, sizeof(info->description),
             "1D forward complex FFT, N=%llu, batch=%llu",
             (unsigned long long)length, (unsigned long long)batch);
    snprintf(info->precision_label, sizeof(info->precision_label), "%s", fp64 ? "FP64" : "FP32");
    info->primary_work = length > 1U
        ? 5.0 * (double)batch * (double)length * (double)ctx->log2_n * 1.0e-9
        : (double)batch * 1.0e-9;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "GFLOP/s");
    info->secondary_work = (double)total_elements * 1.0e-6;
    snprintf(info->secondary_unit, sizeof(info->secondary_unit), "MSamples/s");
    info->input_host_bytes = total_bytes;
    info->output_host_bytes = total_bytes;

    *bench_ctx = ctx;
    return true;
}

static void fft_cleanup_backend(void *raw_ctx, bench_backend_id kind, void *raw_be)
{
    (void)raw_ctx;
    (void)kind;
    fft_bench_be *be = raw_be;
    if (be == NULL) {
        return;
    }
    if (be->vk != NULL) {
        raw_vk_pipeline_destroy(be->vk, be->vk_pipe);
        raw_vk_buffer_destroy(be->vk, be->vk_a);
        raw_vk_buffer_destroy(be->vk, be->vk_b);
        raw_vk_destroy(be->vk);
    }
    if (be->sc != NULL) {
        sulfur_bench_pipeline_destroy(&be->sc_pipe);
        sulfur_buffer_destroy(be->sc_a);
        sulfur_buffer_destroy(be->sc_b);
        sulfur_bench_compute_destroy(be->sc);
    }
    sulfur_math_context_destroy(be->math);
    bench_pool_destroy(be->pool);
    free(be->tmp);
    free(be->output);
    free(be);
}

static bool fft_init_backend(void *raw_ctx, bench_backend_id kind, void **be_ctx,
                             bench_init_info *init, char *skip_reason, size_t skip_size)
{
    const fft_bench_ctx *ctx = raw_ctx;
    fft_bench_be *be = calloc(1U, sizeof(*be));
    if (be == NULL) {
        snprintf(skip_reason, skip_size, "host allocation failed");
        return false;
    }
    be->ctx = ctx;
    be->output = malloc((size_t)ctx->total_bytes);
    if (be->output == NULL) {
        fft_cleanup_backend(raw_ctx, kind, be);
        snprintf(skip_reason, skip_size, "output allocation failed");
        return false;
    }
    init->host_bytes = ctx->total_bytes;

    if (kind == BENCH_BACKEND_NATIVE_MULTI) {
        be->pool = bench_pool_create(ctx->cfg.threads);
        if (be->pool == NULL) {
            fft_cleanup_backend(raw_ctx, kind, be);
            snprintf(skip_reason, skip_size, "thread pool creation failed");
            return false;
        }
        if (ctx->batch == 1U && ctx->length > 1U) {
            be->tmp = malloc((size_t)ctx->total_bytes);
            if (be->tmp == NULL) {
                fft_cleanup_backend(raw_ctx, kind, be);
                snprintf(skip_reason, skip_size, "scratch allocation failed");
                return false;
            }
            init->host_bytes += ctx->total_bytes;
        }
    } else if (kind == BENCH_BACKEND_RAW_VULKAN || kind == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (ctx->total_elements > UINT32_MAX || ctx->log2_n > 30U) {
            fft_cleanup_backend(raw_ctx, kind, be);
            snprintf(skip_reason, skip_size, "FFT size exceeds shader 32-bit index range");
            return false;
        }
        const void *spirv = ctx->fp64 ? (const void *)bench_fft_fp64_spirv
                                      : (const void *)bench_fft_fp32_spirv;
        const size_t spirv_size = ctx->fp64 ? sizeof(bench_fft_fp64_spirv)
                                            : sizeof(bench_fft_fp32_spirv);
        const uint32_t push_size = ctx->fp64 ? (uint32_t)sizeof(fft_bench_push_f64)
                                             : (uint32_t)sizeof(fft_bench_push_f32);
        const uint64_t total_butterflies = ctx->length > 1U
            ? ctx->batch * (ctx->length >> 1U) : 1U;
        const uint32_t groups = (uint32_t)((total_butterflies - 1U) / 256U + 1U);

        if (kind == BENCH_BACKEND_RAW_VULKAN) {
            raw_vk_device_info device;
            if (!raw_vk_create(ctx->cfg.gpu_index, ctx->fp64, &be->vk, &device,
                               skip_reason, skip_size)) {
                fft_cleanup_backend(raw_ctx, kind, be);
                return false;
            }
            snprintf(init->device_label, sizeof(init->device_label), "%.127s", device.name);
            be->wg_x = groups > device.max_workgroups[0] ? device.max_workgroups[0] : groups;
            be->wg_y = be->wg_x == 0U ? 0U : (groups - 1U) / be->wg_x + 1U;
            if (ctx->total_bytes > device.max_storage_range ||
                be->wg_y > device.max_workgroups[1] ||
                !raw_vk_buffer_create(be->vk, ctx->total_bytes, true, &be->vk_a) ||
                !raw_vk_buffer_create(be->vk, ctx->total_bytes, true, &be->vk_b) ||
                !raw_vk_pipeline_create(be->vk, spirv, spirv_size, 2U, push_size, &be->vk_pipe)) {
                fft_cleanup_backend(raw_ctx, kind, be);
                snprintf(skip_reason, skip_size, "raw Vulkan FFT exceeds device limits");
                return false;
            }
        } else {
            sulfur_device_information device;
            if (!sulfur_bench_compute_create(ctx->cfg.gpu_index, ctx->fp64, &be->sc, &device,
                                             skip_reason, skip_size)) {
                fft_cleanup_backend(raw_ctx, kind, be);
                return false;
            }
            snprintf(init->device_label, sizeof(init->device_label), "%.127s", device.name);
            const sulfur_compute_binding_description bindings[2] = {
                {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
                {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
            };
            const uint32_t local[3] = {256U, 1U, 1U};
            be->wg_x = groups > device.limits.max_workgroup_count[0]
                ? device.limits.max_workgroup_count[0] : groups;
            be->wg_y = be->wg_x == 0U ? 0U : (groups - 1U) / be->wg_x + 1U;
            if (ctx->total_bytes > device.limits.max_storage_buffer_range ||
                be->wg_y > device.limits.max_workgroup_count[1] ||
                !sulfur_bench_buffer_create(be->sc, ctx->total_bytes, &be->sc_a) ||
                !sulfur_bench_buffer_create(be->sc, ctx->total_bytes, &be->sc_b) ||
                !sulfur_bench_pipeline_create(be->sc, spirv, spirv_size, bindings, 2U,
                                              push_size, local, 0U, ctx->fp64, &be->sc_pipe)) {
                fft_cleanup_backend(raw_ctx, kind, be);
                snprintf(skip_reason, skip_size, "Sulfur Compute FFT exceeds device limits");
                return false;
            }
        }
        init->device_bytes = ctx->total_bytes * 2U;
    } else if (kind == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&be->math) != SULFUR_STATUS_SUCCESS) {
            fft_cleanup_backend(raw_ctx, kind, be);
            snprintf(skip_reason, skip_size, "Math context creation failed");
            return false;
        }
    }

    *be_ctx = be;
    return true;
}

static bool fft_run_once(void *raw_ctx, bench_backend_id kind, void *raw_be,
                         bench_run_timing *timing, char *err, size_t err_size)
{
    const fft_bench_ctx *ctx = raw_ctx;
    fft_bench_be *be = raw_be;
    const double started = bench_now_seconds();

    if (kind == BENCH_BACKEND_NATIVE_SINGLE) {
        if (ctx->length == 1U) {
            memcpy(be->output, ctx->input, (size_t)ctx->total_bytes);
        } else if (ctx->fp64) {
            const sulfur_complexd *in = ctx->input;
            sulfur_complexd *out = be->output;
            for (uint64_t b = 0U; b < ctx->batch; ++b) {
                fft_bench_cpu_one_f64(in + b * ctx->length, out + b * ctx->length,
                                      ctx->length, ctx->log2_n);
            }
        } else {
            const sulfur_complexf *in = ctx->input;
            sulfur_complexf *out = be->output;
            for (uint64_t b = 0U; b < ctx->batch; ++b) {
                fft_bench_cpu_one_f32(in + b * ctx->length, out + b * ctx->length,
                                      ctx->length, ctx->log2_n);
            }
        }
        timing->total_s = bench_now_seconds() - started;
        timing->compute_host_s = timing->total_s;
        return true;
    }

    if (kind == BENCH_BACKEND_NATIVE_MULTI) {
        if (ctx->length == 1U) {
            memcpy(be->output, ctx->input, (size_t)ctx->total_bytes);
        } else if (ctx->batch > 1U) {
            bench_pool_parallel_for(be->pool, ctx->batch, fft_mt_batch_worker, be);
        } else {
            const uint64_t half = ctx->length >> 1U;
            for (uint32_t s = 0U; s < ctx->log2_n; ++s) {
                const uint32_t rem = ctx->log2_n - s;
                void *dst = (rem & 1U) != 0U ? be->output : be->tmp;
                const void *src = s == 0U ? ctx->input : (dst == be->output ? be->tmp : be->output);
                const uint64_t m = 1ULL << s;
                const double angle_step = -SULFUR_MATH_PI_F64 / (double)m;
                fft_stockham_arg arg = {
                    .src = src,
                    .dst = dst,
                    .half_length = half,
                    .m = m,
                    .angle_step = angle_step,
                    .w_step_re = cos(angle_step),
                    .w_step_im = sin(angle_step),
                    .fp64 = ctx->fp64,
                };
                bench_pool_parallel_for(be->pool, half, fft_mt_stockham_worker, &arg);
            }
        }
        timing->total_s = bench_now_seconds() - started;
        timing->compute_host_s = timing->total_s;
        return true;
    }

    if (kind == BENCH_BACKEND_RAW_VULKAN || kind == BENCH_BACKEND_SULFUR_COMPUTE) {
        fft_bench_push_f32 pushes_f32[32];
        fft_bench_push_f64 pushes_f64[32];
        const uint32_t half_length = ctx->length > 1U ? (uint32_t)(ctx->length >> 1U) : 1U;
        const uint32_t total_butterflies = (uint32_t)(ctx->batch * half_length);

        for (uint32_t s = 0U; s < ctx->log2_n; ++s) {
            if (ctx->fp64) {
                pushes_f64[s] = (fft_bench_push_f64){
                    .half_length = half_length,
                    .log2_half = ctx->log2_n - 1U,
                    .log2_length = ctx->log2_n,
                    .stage = s,
                    .total_butterflies = total_butterflies,
                    .inverse = 0U,
                    .scale = 1.0,
                    .pad = 0.0,
                };
            } else {
                pushes_f32[s] = (fft_bench_push_f32){
                    .half_length = half_length,
                    .log2_half = ctx->log2_n - 1U,
                    .log2_length = ctx->log2_n,
                    .stage = s,
                    .total_butterflies = total_butterflies,
                    .inverse = 0U,
                    .scale = 1.0f,
                    .pad = 0.0f,
                };
            }
        }

        bool ok = false;
        if (kind == BENCH_BACKEND_RAW_VULKAN) {
            ok = raw_vk_upload(be->vk, be->vk_a, ctx->input, ctx->total_bytes, &timing->upload_s);
            if (ok && ctx->log2_n > 0U) {
                raw_vk_buffer *ping[2] = {be->vk_a, be->vk_b};
                raw_vk_buffer *pong[2] = {be->vk_b, be->vk_a};
                raw_vk_dispatch_step steps[32];
                for (uint32_t s = 0U; s < ctx->log2_n; ++s) {
                    steps[s] = (raw_vk_dispatch_step){
                        .pipeline = be->vk_pipe,
                        .buffers = (s & 1U) == 0U ? ping : pong,
                        .buffer_count = 2U,
                        .push_constants = ctx->fp64 ? (const void *)&pushes_f64[s]
                                                    : (const void *)&pushes_f32[s],
                        .push_constant_size = ctx->fp64 ? (uint32_t)sizeof(fft_bench_push_f64)
                                                        : (uint32_t)sizeof(fft_bench_push_f32),
                        .workgroups = {be->wg_x, be->wg_y, 1U},
                    };
                }
                ok = raw_vk_execute_steps(be->vk, steps, ctx->log2_n,
                                          &timing->compute_host_s, &timing->compute_device_s);
                timing->has_device_time = raw_vk_info(be->vk)->supports_timestamps;
            }
            if (ok) {
                raw_vk_buffer *final_buf = (ctx->log2_n & 1U) != 0U ? be->vk_b : be->vk_a;
                ok = raw_vk_readback(be->vk, final_buf, be->output, ctx->total_bytes,
                                     &timing->readback_s);
            }
        } else {
            ok = sulfur_bench_upload(be->sc, be->sc_a, ctx->input, ctx->total_bytes,
                                     &timing->upload_s);
            if (ok && ctx->log2_n > 0U) {
                sulfur_buffer *ping[2] = {be->sc_a, be->sc_b};
                sulfur_buffer *pong[2] = {be->sc_b, be->sc_a};
                const uint64_t sizes[2] = {ctx->total_bytes, ctx->total_bytes};
                sulfur_bench_step steps[32];
                for (uint32_t s = 0U; s < ctx->log2_n; ++s) {
                    steps[s] = (sulfur_bench_step){
                        .pipe = &be->sc_pipe,
                        .buffers = (s & 1U) == 0U ? ping : pong,
                        .sizes = sizes,
                        .buffer_count = 2U,
                        .push_constants = ctx->fp64 ? (const void *)&pushes_f64[s]
                                                    : (const void *)&pushes_f32[s],
                        .push_constant_size = ctx->fp64 ? (uint32_t)sizeof(fft_bench_push_f64)
                                                        : (uint32_t)sizeof(fft_bench_push_f32),
                        .workgroups = {be->wg_x, be->wg_y, 1U},
                    };
                }
                ok = sulfur_bench_execute_steps(steps, ctx->log2_n,
                                                &timing->compute_host_s,
                                                &timing->compute_device_s,
                                                &timing->has_device_time);
            }
            if (ok) {
                sulfur_buffer *final_buf = (ctx->log2_n & 1U) != 0U ? be->sc_b : be->sc_a;
                ok = sulfur_bench_readback(be->sc, final_buf, be->output, ctx->total_bytes,
                                           &timing->readback_s);
            }
        }
        if (!ok) {
            snprintf(err, err_size, "FFT GPU execution failed");
            return false;
        }
        timing->total_s = bench_now_seconds() - started;
        return true;
    }

    const sulfur_status st = ctx->fp64
        ? sulfur_fft_1d_f64(be->math, ctx->input, be->output, ctx->length, ctx->batch,
                            SULFUR_FFT_FORWARD)
        : sulfur_fft_1d_f32(be->math, ctx->input, be->output, ctx->length, ctx->batch,
                            SULFUR_FFT_FORWARD);
    timing->total_s = bench_now_seconds() - started;
    timing->compute_host_s = timing->total_s;
    if (st != SULFUR_STATUS_SUCCESS) {
        snprintf(err, err_size, "Sulfur FFT: %s", sulfur_status_string(st));
        return false;
    }
    bench_apply_sulfur_diag(be->math, timing);
    return true;
}

static bool fft_ensure_reference(fft_bench_ctx *ctx)
{
    if (ctx->ref_out != NULL) {
        return true;
    }
    ctx->ref_out = malloc((size_t)ctx->total_bytes);
    if (ctx->ref_out == NULL) {
        return false;
    }
    if (ctx->length == 1U) {
        memcpy(ctx->ref_out, ctx->input, (size_t)ctx->total_bytes);
    } else if (ctx->fp64) {
        const sulfur_complexd *in = ctx->input;
        sulfur_complexd *ref = ctx->ref_out;
        for (uint64_t b = 0U; b < ctx->batch; ++b) {
            fft_bench_cpu_one_f64(in + b * ctx->length, ref + b * ctx->length,
                                  ctx->length, ctx->log2_n);
        }
    } else {
        const sulfur_complexf *in = ctx->input;
        sulfur_complexf *ref = ctx->ref_out;
        for (uint64_t b = 0U; b < ctx->batch; ++b) {
            fft_bench_cpu_one_f32(in + b * ctx->length, ref + b * ctx->length,
                                  ctx->length, ctx->log2_n);
        }
    }
    return true;
}

static void fft_verify(void *raw_ctx, bench_backend_id kind, void *raw_be,
                       bench_verify_info *result)
{
    (void)kind;
    fft_bench_ctx *ctx = raw_ctx;
    const fft_bench_be *be = raw_be;
    if (!fft_ensure_reference(ctx)) {
        result->passed = false;
        snprintf(result->summary, sizeof(result->summary), "reference allocation failed");
        return;
    }

    bool all_finite = true;
    double max_abs = 0.0;
    double err_sq = 0.0;
    double ref_sq = 0.0;
    double out_energy = 0.0;

    if (ctx->fp64) {
        const sulfur_complexd *out = be->output;
        const sulfur_complexd *ref = ctx->ref_out;
        for (uint64_t i = 0U; i < ctx->total_elements; ++i) {
            if (!isfinite(out[i].re) || !isfinite(out[i].im)) {
                all_finite = false;
                continue;
            }
            const double dre = out[i].re - ref[i].re;
            const double dim = out[i].im - ref[i].im;
            const double d2 = dre * dre + dim * dim;
            const double abs_err = sqrt(d2);
            if (abs_err > max_abs) {
                max_abs = abs_err;
            }
            err_sq += d2;
            ref_sq += ref[i].re * ref[i].re + ref[i].im * ref[i].im;
            out_energy += out[i].re * out[i].re + out[i].im * out[i].im;
        }
    } else {
        const sulfur_complexf *out = be->output;
        const sulfur_complexf *ref = ctx->ref_out;
        for (uint64_t i = 0U; i < ctx->total_elements; ++i) {
            if (!isfinite(out[i].re) || !isfinite(out[i].im)) {
                all_finite = false;
                continue;
            }
            const double dre = (double)out[i].re - (double)ref[i].re;
            const double dim = (double)out[i].im - (double)ref[i].im;
            const double d2 = dre * dre + dim * dim;
            const double abs_err = sqrt(d2);
            if (abs_err > max_abs) {
                max_abs = abs_err;
            }
            err_sq += d2;
            ref_sq += (double)ref[i].re * (double)ref[i].re +
                      (double)ref[i].im * (double)ref[i].im;
            out_energy += (double)out[i].re * (double)out[i].re +
                          (double)out[i].im * (double)out[i].im;
        }
    }

    const double rel_l2 = sqrt(err_sq / fmax(ref_sq, 1.0e-30));
    const double parseval_rel = fabs(out_energy / (double)ctx->length - ctx->input_energy) /
                                fmax(ctx->input_energy, 1.0e-30);
    const double tol = ctx->fp64 ? 1.0e-11 : 5.0e-4;

    result->passed = all_finite && rel_l2 <= tol && parseval_rel <= tol;
    result->max_abs_err = max_abs;
    result->max_rel_err = rel_l2;
    snprintf(result->summary, sizeof(result->summary),
             "rel_l2=%.3e parseval=%.3e max_abs=%.3e",
             rel_l2, parseval_rel, max_abs);
}

static void fft_destroy(void *raw_ctx)
{
    fft_bench_ctx *ctx = raw_ctx;
    if (ctx == NULL) {
        return;
    }
    free(ctx->input);
    free(ctx->ref_out);
    free(ctx);
}

const bench_descriptor *bench_fft_descriptor(void)
{
    static const bench_descriptor descriptor = {
        .name = "fft",
        .title = "1D Complex Power-of-Two FFT",
        .discipline = "Numerical Mathematics",
        .size_summary = "small=4K, medium=64K, large=1M, extreme=16M",
        .prepare = fft_prepare,
        .init_backend = fft_init_backend,
        .run_once = fft_run_once,
        .verify = fft_verify,
        .cleanup_backend = fft_cleanup_backend,
        .destroy = fft_destroy,
    };
    return &descriptor;
}
