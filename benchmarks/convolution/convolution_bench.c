#include "benchmarks/benchmark.h"

#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "benchmarks/convolution/gauss_h_fp32.inc"
#include "benchmarks/convolution/gauss_h_fp64.inc"
#include "benchmarks/convolution/gauss_v_fp32.inc"
#include "benchmarks/convolution/gauss_v_fp64.inc"

typedef struct conv_push { uint32_t width, height, radius, pad; } conv_push;

typedef struct conv_ctx {
    bench_config cfg;
    uint32_t width;
    uint32_t height;
    uint32_t radius;
    double sigma;
    uint32_t passes;
    bool fp64;
    uint64_t image_bytes;
    uint64_t kernel_bytes;
    void *input;
    void *weights;
    void *ref_out;
} conv_ctx;

typedef struct conv_be {
    void *out;
    void *tmp;
    bench_thread_pool *pool;
    raw_vk_context *vk;
    raw_vk_buffer *vk_in;
    raw_vk_buffer *vk_tmp;
    raw_vk_buffer *vk_out;
    raw_vk_buffer *vk_kern;
    raw_vk_pipeline *vk_h;
    raw_vk_pipeline *vk_v;
    sulfur_bench_compute *sc;
    sulfur_buffer *sc_in;
    sulfur_buffer *sc_tmp;
    sulfur_buffer *sc_out;
    sulfur_buffer *sc_kern;
    sulfur_bench_pipeline sc_h;
    sulfur_bench_pipeline sc_v;
    sulfur_math_context *math_ctx;
} conv_be;

typedef struct conv_mt_arg {
    const conv_ctx *ctx;
    const void *src;
    void *dst;
} conv_mt_arg;

static void conv_h_slice(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const conv_mt_arg *arg = raw;
    const conv_ctx *ctx = arg->ctx;
    const int w = (int)ctx->width;
    const int r = (int)ctx->radius;
    if (ctx->fp64) {
        const double *src = arg->src, *kw = ctx->weights;
        double *dst = arg->dst;
        for (uint64_t y = begin; y < end; ++y) {
            const size_t row = (size_t)y * ctx->width;
            for (int x = 0; x < w; ++x) {
                double acc = 0.0;
                for (int k = -r; k <= r; ++k) {
                    int sx = x + k;
                    if (sx < 0) sx = 0; else if (sx >= w) sx = w - 1;
                    acc += src[row + (size_t)sx] * kw[k + r];
                }
                dst[row + (size_t)x] = acc;
            }
        }
    } else {
        const float *src = arg->src, *kw = ctx->weights;
        float *dst = arg->dst;
        for (uint64_t y = begin; y < end; ++y) {
            const size_t row = (size_t)y * ctx->width;
            for (int x = 0; x < w; ++x) {
                float acc = 0.0f;
                for (int k = -r; k <= r; ++k) {
                    int sx = x + k;
                    if (sx < 0) sx = 0; else if (sx >= w) sx = w - 1;
                    acc += src[row + (size_t)sx] * kw[k + r];
                }
                dst[row + (size_t)x] = acc;
            }
        }
    }
}

static void conv_v_slice(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const conv_mt_arg *arg = raw;
    const conv_ctx *ctx = arg->ctx;
    const int h = (int)ctx->height;
    const int r = (int)ctx->radius;
    const size_t row_bytes = (size_t)ctx->width * (ctx->fp64 ? sizeof(double) : sizeof(float));
    if (ctx->fp64) {
        const double *src = arg->src, *kw = ctx->weights;
        double *dst = arg->dst;
        for (uint64_t y = begin; y < end; ++y) {
            double *orow = &dst[(size_t)y * ctx->width];
            memset(orow, 0, row_bytes);
            for (int k = -r; k <= r; ++k) {
                int sy = (int)y + k;
                if (sy < 0) sy = 0; else if (sy >= h) sy = h - 1;
                const double wk = kw[k + r];
                const double *srow = &src[(size_t)sy * ctx->width];
                for (uint32_t x = 0U; x < ctx->width; ++x) orow[x] += srow[x] * wk;
            }
        }
    } else {
        const float *src = arg->src, *kw = ctx->weights;
        float *dst = arg->dst;
        for (uint64_t y = begin; y < end; ++y) {
            float *orow = &dst[(size_t)y * ctx->width];
            memset(orow, 0, row_bytes);
            for (int k = -r; k <= r; ++k) {
                int sy = (int)y + k;
                if (sy < 0) sy = 0; else if (sy >= h) sy = h - 1;
                const float wk = kw[k + r];
                const float *srow = &src[(size_t)sy * ctx->width];
                for (uint32_t x = 0U; x < ctx->width; ++x) orow[x] += srow[x] * wk;
            }
        }
    }
}

static bool conv_prepare(const bench_config *cfg, void **bench_ctx, bench_workload_info *info,
                         char *err, size_t err_size)
{
    static const uint32_t dim_presets[4] = {1024U, 4096U, 8192U, 16384U};
    const uint32_t def = dim_presets[cfg->size];
    const uint32_t width = cfg->conv_width != 0U ? cfg->conv_width : def;
    const uint32_t height = cfg->conv_height != 0U ? cfg->conv_height : def;
    const uint32_t radius = cfg->conv_radius_explicit ? cfg->conv_radius : 15U;
    const double sigma = cfg->conv_sigma > 0.0 ? cfg->conv_sigma
                                               : (radius > 0U ? (double)radius / 3.0 : 1.0);
    const uint32_t passes = cfg->conv_passes != 0U ? cfg->conv_passes : 1U;
    const bool fp64 = cfg->precision == BENCH_PREC_FP64;
    const uint64_t elem = fp64 ? sizeof(double) : sizeof(float);

    uint64_t pixels = 0U, ibytes = 0U;
    if (!bench_mul_u64(width, height, &pixels) || !bench_mul_u64(pixels, elem, &ibytes) ||
        ibytes > SIZE_MAX) {
        snprintf(err, err_size, "image dimensions overflow");
        return false;
    }
    const uint64_t kbytes = (uint64_t)(2U * radius + 1U) * elem;

    conv_ctx *ctx = calloc(1U, sizeof(*ctx));
    if (ctx == NULL) return false;
    ctx->cfg = *cfg;
    ctx->width = width; ctx->height = height; ctx->radius = radius;
    ctx->sigma = sigma; ctx->passes = passes; ctx->fp64 = fp64;
    ctx->image_bytes = ibytes; ctx->kernel_bytes = kbytes;
    ctx->input = malloc((size_t)ibytes);
    ctx->weights = malloc((size_t)kbytes);
    if (ctx->input == NULL || ctx->weights == NULL) {
        free(ctx->input); free(ctx->weights); free(ctx);
        snprintf(err, err_size, "allocation failed");
        return false;
    }
    const sulfur_status ks = fp64
        ? sulfur_gaussian_kernel_f64(radius, sigma, ctx->weights)
        : sulfur_gaussian_kernel_f32(radius, (float)sigma, ctx->weights);
    if (ks != SULFUR_STATUS_SUCCESS) {
        free(ctx->input); free(ctx->weights); free(ctx);
        snprintf(err, err_size, "gaussian kernel generation failed");
        return false;
    }

    uint64_t rng = cfg->seed ^ 0xC0470100ULL;
    for (uint64_t i = 0U; i < pixels; ++i) {
        const double v = bench_rand_unit(&rng);
        if (fp64) ((double *)ctx->input)[i] = v;
        else ((float *)ctx->input)[i] = (float)v;
    }

    if (pixels <= (4096ULL * 4096ULL)) {
        ctx->ref_out = malloc((size_t)ibytes);
        void *tmp = malloc((size_t)ibytes);
        if (ctx->ref_out != NULL && tmp != NULL) {
            bench_thread_pool *pool = bench_pool_create(cfg->threads);
            for (uint32_t p = 0U; p < passes; ++p) {
                conv_mt_arg ha = {ctx, p == 0U ? ctx->input : ctx->ref_out, tmp};
                bench_pool_parallel_for(pool, height, conv_h_slice, &ha);
                conv_mt_arg va = {ctx, tmp, ctx->ref_out};
                bench_pool_parallel_for(pool, height, conv_v_slice, &va);
            }
            bench_pool_destroy(pool);
        }
        free(tmp);
    }

    const uint32_t taps = 2U * radius + 1U;
    snprintf(info->description, sizeof(info->description),
             "%u x %u separable Gaussian (r=%u, sigma=%.2f, passes=%u)",
             width, height, radius, sigma, passes);
    snprintf(info->precision_label, sizeof(info->precision_label), "%s", fp64 ? "FP64" : "FP32");
    info->primary_work = (double)pixels * (double)passes * 1.0e-6;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "MPix/s");
    info->secondary_work = 4.0 * (double)taps * (double)pixels * (double)passes * 1.0e-9;
    snprintf(info->secondary_unit, sizeof(info->secondary_unit), "GFLOP/s");
    info->input_host_bytes = ibytes + kbytes;
    info->output_host_bytes = ibytes;
    *bench_ctx = ctx;
    return true;
}

static void conv_cleanup_backend(void *raw_ctx, bench_backend_id backend, void *raw_be)
{
    (void)raw_ctx; (void)backend;
    conv_be *be = raw_be;
    if (be == NULL) return;
    free(be->out); free(be->tmp);
    bench_pool_destroy(be->pool);
    if (be->vk != NULL) {
        raw_vk_pipeline_destroy(be->vk, be->vk_h);
        raw_vk_pipeline_destroy(be->vk, be->vk_v);
        raw_vk_buffer_destroy(be->vk, be->vk_in);
        raw_vk_buffer_destroy(be->vk, be->vk_tmp);
        raw_vk_buffer_destroy(be->vk, be->vk_out);
        raw_vk_buffer_destroy(be->vk, be->vk_kern);
        raw_vk_destroy(be->vk);
    }
    if (be->sc != NULL) {
        sulfur_bench_pipeline_destroy(&be->sc_h);
        sulfur_bench_pipeline_destroy(&be->sc_v);
        sulfur_buffer_destroy(be->sc_in);
        sulfur_buffer_destroy(be->sc_tmp);
        sulfur_buffer_destroy(be->sc_out);
        sulfur_buffer_destroy(be->sc_kern);
        sulfur_bench_compute_destroy(be->sc);
    }
    sulfur_math_context_destroy(be->math_ctx);
    free(be);
}

static bool conv_init_backend(void *raw_ctx, bench_backend_id backend, void **be_ctx,
                              bench_init_info *init_info, char *skip_reason, size_t skip_size)
{
    const conv_ctx *ctx = raw_ctx;
    conv_be *be = calloc(1U, sizeof(*be));
    if (be == NULL) return false;
    be->out = malloc((size_t)ctx->image_bytes);
    if (be->out == NULL) {
        free(be);
        snprintf(skip_reason, skip_size, "allocation failed");
        return false;
    }
    init_info->host_bytes = ctx->image_bytes;

    if (backend == BENCH_BACKEND_NATIVE_SINGLE || backend == BENCH_BACKEND_NATIVE_MULTI) {
        be->tmp = malloc((size_t)ctx->image_bytes);
        if (be->tmp == NULL) {
            conv_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "scratch allocation failed");
            return false;
        }
        init_info->host_bytes += ctx->image_bytes;
        if (backend == BENCH_BACKEND_NATIVE_MULTI) {
            be->pool = bench_pool_create(ctx->cfg.threads);
            if (be->pool == NULL) {
                conv_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "thread pool failed");
                return false;
            }
        }
    } else if (backend == BENCH_BACKEND_RAW_VULKAN) {
        raw_vk_device_info vinfo;
        if (!raw_vk_create(ctx->cfg.gpu_index, ctx->fp64, &be->vk, &vinfo,
                           skip_reason, skip_size)) {
            conv_cleanup_backend(raw_ctx, backend, be);
            return false;
        }
        if (ctx->image_bytes > vinfo.max_storage_range) {
            conv_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "image exceeds maxStorageBufferRange");
            return false;
        }
        const void *spv_h = ctx->fp64 ? (const void *)bench_gauss_h_fp64_spirv
                                      : (const void *)bench_gauss_h_fp32_spirv;
        const size_t sz_h = ctx->fp64 ? sizeof(bench_gauss_h_fp64_spirv)
                                      : sizeof(bench_gauss_h_fp32_spirv);
        const void *spv_v = ctx->fp64 ? (const void *)bench_gauss_v_fp64_spirv
                                      : (const void *)bench_gauss_v_fp32_spirv;
        const size_t sz_v = ctx->fp64 ? sizeof(bench_gauss_v_fp64_spirv)
                                      : sizeof(bench_gauss_v_fp32_spirv);
        if (!raw_vk_buffer_create(be->vk, ctx->image_bytes, true, &be->vk_in) ||
            !raw_vk_buffer_create(be->vk, ctx->image_bytes, true, &be->vk_tmp) ||
            !raw_vk_buffer_create(be->vk, ctx->image_bytes, true, &be->vk_out) ||
            !raw_vk_buffer_create(be->vk, ctx->kernel_bytes, true, &be->vk_kern) ||
            !raw_vk_pipeline_create(be->vk, spv_h, sz_h, 3U, sizeof(conv_push), &be->vk_h) ||
            !raw_vk_pipeline_create(be->vk, spv_v, sz_v, 3U, sizeof(conv_push), &be->vk_v)) {
            conv_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "raw Vulkan setup failed");
            return false;
        }
        init_info->device_bytes = ctx->image_bytes * 3U + ctx->kernel_bytes;
    } else if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        sulfur_device_info sinfo;
        if (!sulfur_bench_compute_create(ctx->cfg.gpu_index, ctx->fp64, &be->sc, &sinfo,
                                         skip_reason, skip_size)) {
            conv_cleanup_backend(raw_ctx, backend, be);
            return false;
        }
        if (ctx->image_bytes > sinfo.limits.max_storage_buffer_range) {
            conv_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "image exceeds max_storage_buffer_range");
            return false;
        }
        const sulfur_compute_binding_desc descs[3] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const uint32_t local[3] = {16U, 16U, 1U};
        const void *spv_h = ctx->fp64 ? (const void *)bench_gauss_h_fp64_spirv
                                      : (const void *)bench_gauss_h_fp32_spirv;
        const size_t sz_h = ctx->fp64 ? sizeof(bench_gauss_h_fp64_spirv)
                                      : sizeof(bench_gauss_h_fp32_spirv);
        const void *spv_v = ctx->fp64 ? (const void *)bench_gauss_v_fp64_spirv
                                      : (const void *)bench_gauss_v_fp32_spirv;
        const size_t sz_v = ctx->fp64 ? sizeof(bench_gauss_v_fp64_spirv)
                                      : sizeof(bench_gauss_v_fp32_spirv);
        if (!sulfur_bench_buffer_create(be->sc, ctx->image_bytes, &be->sc_in) ||
            !sulfur_bench_buffer_create(be->sc, ctx->image_bytes, &be->sc_tmp) ||
            !sulfur_bench_buffer_create(be->sc, ctx->image_bytes, &be->sc_out) ||
            !sulfur_bench_buffer_create(be->sc, ctx->kernel_bytes, &be->sc_kern) ||
            !sulfur_bench_pipeline_create(be->sc, spv_h, sz_h, descs, 3U, sizeof(conv_push),
                                          local, 0U, ctx->fp64, &be->sc_h) ||
            !sulfur_bench_pipeline_create(be->sc, spv_v, sz_v, descs, 3U, sizeof(conv_push),
                                          local, 0U, ctx->fp64, &be->sc_v)) {
            conv_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "Sulfur compute setup failed");
            return false;
        }
        init_info->device_bytes = ctx->image_bytes * 3U + ctx->kernel_bytes;
    } else if (backend == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&be->math_ctx) != SULFUR_STATUS_SUCCESS) {
            conv_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "sulfur_math_context_create failed");
            return false;
        }
    }
    *be_ctx = be;
    return true;
}

static bool conv_run_once(void *raw_ctx, bench_backend_id backend, void *raw_be,
                          bench_run_timing *timing, char *err, size_t err_size)
{
    const conv_ctx *ctx = raw_ctx;
    conv_be *be = raw_be;
    const double t0 = bench_now_seconds();

    if (backend == BENCH_BACKEND_NATIVE_SINGLE) {
        for (uint32_t p = 0U; p < ctx->passes; ++p) {
            conv_mt_arg ha = {ctx, p == 0U ? ctx->input : be->out, be->tmp};
            conv_h_slice(&ha, 0U, ctx->height, 0U);
            conv_mt_arg va = {ctx, be->tmp, be->out};
            conv_v_slice(&va, 0U, ctx->height, 0U);
        }
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        for (uint32_t p = 0U; p < ctx->passes; ++p) {
            conv_mt_arg ha = {ctx, p == 0U ? ctx->input : be->out, be->tmp};
            bench_pool_parallel_for(be->pool, ctx->height, conv_h_slice, &ha);
            conv_mt_arg va = {ctx, be->tmp, be->out};
            bench_pool_parallel_for(be->pool, ctx->height, conv_v_slice, &va);
        }
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    const conv_push push = {ctx->width, ctx->height, ctx->radius, 0U};
    const uint32_t wg_x = (ctx->width - 1U) / 16U + 1U;
    const uint32_t wg_y = (ctx->height - 1U) / 16U + 1U;
    if (backend == BENCH_BACKEND_RAW_VULKAN) {
        if (!raw_vk_upload(be->vk, be->vk_in, ctx->input, ctx->image_bytes, &timing->upload_s) ||
            !raw_vk_upload(be->vk, be->vk_kern, ctx->weights, ctx->kernel_bytes, &timing->upload_s)) {
            snprintf(err, err_size, "upload failed");
            return false;
        }
        const uint32_t total_steps = ctx->passes * 2U;
        raw_vk_dispatch_step *steps = calloc(total_steps, sizeof(*steps));
        raw_vk_buffer *(*bufs)[3] = calloc(total_steps, sizeof(*bufs));
        if (steps == NULL || bufs == NULL) {
            free(steps); free(bufs);
            snprintf(err, err_size, "allocation failed");
            return false;
        }
        for (uint32_t p = 0U; p < ctx->passes; ++p) {
            const uint32_t h = p * 2U;
            const uint32_t v = h + 1U;
            bufs[h][0] = p == 0U ? be->vk_in : be->vk_out;
            bufs[h][1] = be->vk_kern;
            bufs[h][2] = be->vk_tmp;
            steps[h] = (raw_vk_dispatch_step){be->vk_h, bufs[h], 3U, &push, sizeof(push),
                                              {wg_x, wg_y, 1U}};
            bufs[v][0] = be->vk_tmp;
            bufs[v][1] = be->vk_kern;
            bufs[v][2] = be->vk_out;
            steps[v] = (raw_vk_dispatch_step){be->vk_v, bufs[v], 3U, &push, sizeof(push),
                                              {wg_x, wg_y, 1U}};
        }
        const bool ok = raw_vk_execute_steps(be->vk, steps, total_steps,
                                             &timing->compute_host_s, &timing->compute_device_s);
        free(steps); free(bufs);
        if (!ok) {
            snprintf(err, err_size, "dispatch failed");
            return false;
        }
        timing->has_device_time = raw_vk_info(be->vk)->supports_timestamps;
        if (!raw_vk_readback(be->vk, be->vk_out, be->out, ctx->image_bytes, &timing->readback_s)) {
            snprintf(err, err_size, "readback failed");
            return false;
        }
        timing->total_s = bench_now_seconds() - t0;
        return true;
    }
    if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (!sulfur_bench_upload(be->sc, be->sc_in, ctx->input, ctx->image_bytes, &timing->upload_s) ||
            !sulfur_bench_upload(be->sc, be->sc_kern, ctx->weights, ctx->kernel_bytes, &timing->upload_s)) {
            snprintf(err, err_size, "upload failed");
            return false;
        }
        const uint64_t sizes[3] = {ctx->image_bytes, ctx->kernel_bytes, ctx->image_bytes};
        const uint32_t total_steps = ctx->passes * 2U;
        sulfur_bench_step *steps = calloc(total_steps, sizeof(*steps));
        sulfur_buffer *(*bufs)[3] = calloc(total_steps, sizeof(*bufs));
        if (steps == NULL || bufs == NULL) {
            free(steps); free(bufs);
            snprintf(err, err_size, "allocation failed");
            return false;
        }
        for (uint32_t p = 0U; p < ctx->passes; ++p) {
            const uint32_t h = p * 2U;
            const uint32_t v = h + 1U;
            bufs[h][0] = p == 0U ? be->sc_in : be->sc_out;
            bufs[h][1] = be->sc_kern;
            bufs[h][2] = be->sc_tmp;
            steps[h] = (sulfur_bench_step){&be->sc_h, bufs[h], sizes, 3U, &push, sizeof(push),
                                           {wg_x, wg_y, 1U}};
            bufs[v][0] = be->sc_tmp;
            bufs[v][1] = be->sc_kern;
            bufs[v][2] = be->sc_out;
            steps[v] = (sulfur_bench_step){&be->sc_v, bufs[v], sizes, 3U, &push, sizeof(push),
                                           {wg_x, wg_y, 1U}};
        }
        const bool ok = sulfur_bench_execute_steps(steps, total_steps, &timing->compute_host_s,
                                                   &timing->compute_device_s,
                                                   &timing->has_device_time);
        free(steps); free(bufs);
        if (!ok) {
            snprintf(err, err_size, "dispatch failed");
            return false;
        }
        if (!sulfur_bench_readback(be->sc, be->sc_out, be->out, ctx->image_bytes, &timing->readback_s)) {
            snprintf(err, err_size, "readback failed");
            return false;
        }
        timing->total_s = bench_now_seconds() - t0;
        return true;
    }
    if (backend == BENCH_BACKEND_SULFUR_MATH) {
        const sulfur_status st = ctx->fp64
            ? sulfur_convolve_gaussian_2d_f64(be->math_ctx, ctx->input, be->out, ctx->width,
                                              ctx->height, ctx->radius, ctx->sigma, ctx->passes)
            : sulfur_convolve_gaussian_2d_f32(be->math_ctx, ctx->input, be->out, ctx->width,
                                              ctx->height, ctx->radius, (float)ctx->sigma,
                                              ctx->passes);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        if (st != SULFUR_STATUS_SUCCESS) {
            snprintf(err, err_size, "sulfur_convolve_gaussian_2d: %s", sulfur_status_string(st));
            return false;
        }
        bench_apply_sulfur_diag(be->math_ctx, timing);
        return true;
    }
    return false;
}

static void conv_verify(void *raw_ctx, bench_backend_id backend, void *raw_be,
                        bench_verify_info *out)
{
    (void)backend;
    const conv_ctx *ctx = raw_ctx;
    const conv_be *be = raw_be;
    const uint64_t pixels = (uint64_t)ctx->width * (uint64_t)ctx->height;
    const double tol = ctx->fp64 ? 1.0e-11 : 1.0e-4;
    double max_abs = 0.0;
    bool ok = true;

    for (uint64_t i = 0U; i < pixels; ++i) {
        const double g = ctx->fp64 ? ((const double *)be->out)[i]
                                   : (double)((const float *)be->out)[i];
        if (!isfinite(g) || g < -1.0e-3 || g > 1.0 + 1.0e-3) {
            ok = false;
            break;
        }
        if (ctx->ref_out != NULL) {
            const double r = ctx->fp64 ? ((const double *)ctx->ref_out)[i]
                                       : (double)((const float *)ctx->ref_out)[i];
            const double e = fabs(g - r);
            if (e > max_abs) max_abs = e;
            if (e > tol) ok = false;
        }
    }
    if (ctx->ref_out == NULL && ok && ctx->passes == 1U) {
        /* Exact 2D separable spot check on corners, borders, and interior */
        const int w = (int)ctx->width, h = (int)ctx->height, r = (int)ctx->radius;
        uint64_t rng = ctx->cfg.seed ^ 0x5077C4ECULL;
        for (uint32_t s = 0U; s < 512U; ++s) {
            const int x = (s < 4U) ? ((s & 1U) ? w - 1 : 0) : (int)(bench_splitmix64(&rng) % ctx->width);
            const int y = (s < 4U) ? ((s & 2U) ? h - 1 : 0) : (int)(bench_splitmix64(&rng) % ctx->height);
            double exp = 0.0;
            for (int ky = -r; ky <= r; ++ky) {
                int sy = y + ky;
                if (sy < 0) sy = 0; else if (sy >= h) sy = h - 1;
                double row_acc = 0.0;
                for (int kx = -r; kx <= r; ++kx) {
                    int sx = x + kx;
                    if (sx < 0) sx = 0; else if (sx >= w) sx = w - 1;
                    const double iv = ctx->fp64 ? ((const double *)ctx->input)[(size_t)sy * ctx->width + (size_t)sx]
                                                : (double)((const float *)ctx->input)[(size_t)sy * ctx->width + (size_t)sx];
                    const double wx = ctx->fp64 ? ((const double *)ctx->weights)[kx + r]
                                                : (double)((const float *)ctx->weights)[kx + r];
                    row_acc += iv * wx;
                }
                const double wy = ctx->fp64 ? ((const double *)ctx->weights)[ky + r]
                                            : (double)((const float *)ctx->weights)[ky + r];
                exp += row_acc * wy;
            }
            const double g = ctx->fp64 ? ((const double *)be->out)[(size_t)y * ctx->width + (size_t)x]
                                       : (double)((const float *)be->out)[(size_t)y * ctx->width + (size_t)x];
            const double e = fabs(g - exp);
            if (e > max_abs) max_abs = e;
            if (e > tol) ok = false;
        }
    }
    out->passed = ok;
    out->max_abs_err = max_abs;
    snprintf(out->summary, sizeof(out->summary), "max_abs=%.2e", max_abs);
}

static void conv_destroy(void *raw_ctx)
{
    conv_ctx *ctx = raw_ctx;
    if (ctx == NULL) return;
    free(ctx->input); free(ctx->weights); free(ctx->ref_out);
    free(ctx);
}

const bench_descriptor *bench_convolution_descriptor(void)
{
    static const bench_descriptor desc = {
        .name = "convolution",
        .title = "2D Separable Gaussian Convolution",
        .discipline = "Signal / Image Processing",
        .size_summary = "small=1024^2, medium=4096^2, large=8192^2, extreme=16384^2 (r=15)",
        .prepare = conv_prepare,
        .init_backend = conv_init_backend,
        .run_once = conv_run_once,
        .verify = conv_verify,
        .cleanup_backend = conv_cleanup_backend,
        .destroy = conv_destroy,
    };
    return &desc;
}
